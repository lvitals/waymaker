/*
 * sysmon.c -- CPU, memory, network and programs, from /proc and /sys
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#define _DEFAULT_SOURCE	/* getifaddrs (BSD, Linux) next to POSIX */
#include "sysmon.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#ifdef __linux__
#include <stdint.h>
#include <net/if.h>
#include <sys/time.h>
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>
#endif

static FILE *open_at(const char *root, const char *path)
{
	char full[512];

	snprintf(full, sizeof(full), "%s%s", root ? root : "", path);
	return fopen(full, "r");
}

/* the first line of a small file, without its newline; 0: none */
static int read_line(const char *root, const char *path, char *buf, size_t size)
{
	FILE *fp = open_at(root, path);
	size_t n;

	if (fp == NULL)
		return 0;
	if (fgets(buf, (int)size, fp) == NULL) {
		fclose(fp);
		return 0;
	}
	fclose(fp);
	n = strlen(buf);
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		buf[--n] = 0;
	return 1;
}

static long long read_number(const char *root, const char *path, long long fallback)
{
	char buf[64], *end;
	long long v;

	if (!read_line(root, path, buf, sizeof(buf)))
		return fallback;
	v = strtoll(buf, &end, 10);
	return end == buf ? fallback : v;
}

static void push(double *history, double v)
{
	memmove(history, history + 1, sizeof(double) * (SYS_HISTORY - 1));
	history[SYS_HISTORY - 1] = v;
}

double sys_now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

/* --- CPU ---------------------------------------------------------------- */

/* the CPU's sensor: the first hwmon of a known CPU driver, else the ACPI zone */
static int cpu_temperature(const char *root)
{
	static const char *const drivers[] = { "coretemp", "k10temp", "zenpower", "cpu_thermal", "soc_thermal",
		"acpitz", NULL };
	char dir[512], path[600], name[64];
	struct dirent *e;
	DIR *d;
	int best = -1, rank = 99, i;

	snprintf(dir, sizeof(dir), "%s/sys/class/hwmon", root);
	d = opendir(dir);
	if (d == NULL)
		return -1;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "/sys/class/hwmon/%s/name", e->d_name);
		if (!read_line(root, path, name, sizeof(name)))
			continue;
		for (i = 0; drivers[i] && i < rank; i++)
			if (strcmp(name, drivers[i]) == 0) {
				long long t;

				snprintf(path, sizeof(path), "/sys/class/hwmon/%s/temp1_input", e->d_name);
				t = read_number(root, path, -1);
				if (t > 0) {
					best = (int)(t / 1000);
					rank = i;
				}
				break;
			}
	}
	closedir(d);
	return best;
}

static void cpu_model(SysCpu *c, const char *root)
{
	FILE *fp = open_at(root, "/proc/cpuinfo");
	char line[256];

	if (fp == NULL)
		return;
	while (fgets(line, sizeof(line), fp))
		if (strncmp(line, "model name", 10) == 0 || strncmp(line, "Model", 5) == 0) {
			char *v = strchr(line, ':'), *s;

			if (v == NULL)
				continue;
			for (v++; *v == ' ' || *v == '\t'; v++)
				;
			snprintf(c->model, sizeof(c->model), "%s", v);
			s = c->model + strlen(c->model);
			while (s > c->model && (s[-1] == '\n' || s[-1] == ' '))
				*--s = 0;
			break;
		}
	fclose(fp);
}

int sys_cpu_read(SysCpu *c, const char *root)
{
	FILE *fp = open_at(root, "/proc/stat");
	char line[512], path[128];
	int max = -1, i;

	if (fp == NULL)
		return 0;
	while (fgets(line, sizeof(line), fp)) {
		unsigned long long v[10] = { 0 }, total = 0, idle;
		int index, k, n;
		char *s;

		if (strncmp(line, "cpu", 3) != 0)
			break;
		if (line[3] == ' ')
			index = SYS_MAX_CPUS;	/* all of them */
		else if (isdigit((unsigned char)line[3]))
			index = atoi(line + 3);
		else
			continue;
		if (index < 0 || index > SYS_MAX_CPUS)
			continue;
		s = line + 3;
		while (*s && *s != ' ')
			s++;
		n = sscanf(s, "%llu %llu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4],
			   &v[5], &v[6], &v[7], &v[8], &v[9]);
		if (n < 4)
			continue;
		/* guest time is in user time already */
		for (k = 0; k < 8 && k < n; k++)
			total += v[k];
		idle = v[3] + (n > 4 ? v[4] : 0);
		if (c->primed && total > c->prevTotal[index]) {
			unsigned long long dt = total - c->prevTotal[index], di = idle - c->prevIdle[index];
			double use = 100.0 * (double)(dt - (di < dt ? di : dt)) / (double)dt;

			if (index == SYS_MAX_CPUS)
				c->total = use;
			else
				c->core[index] = use;
		}
		c->prevTotal[index] = total;
		c->prevIdle[index] = idle;
		if (index < SYS_MAX_CPUS && index > max)
			max = index;
	}
	fclose(fp);
	c->ncpu = max + 1;
	if (c->primed)
		push(c->history, c->total);
	c->primed = 1;
	for (i = 0; i < c->ncpu; i++) {
		snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i);
		c->mhz[i] = (int)(read_number(root, path, 0) / 1000);
	}
	if (read_line(root, "/proc/loadavg", line, sizeof(line)))
		sscanf(line, "%lf %lf %lf %d/%d", &c->load[0], &c->load[1], &c->load[2], &c->running, &c->tasks);
	if (read_line(root, "/proc/uptime", line, sizeof(line)))
		c->uptime = atof(line);
	c->temp = cpu_temperature(root);
	if (c->model[0] == 0)
		cpu_model(c, root);
	return 1;
}

/* --- memory ------------------------------------------------------------- */

int sys_mem_read(SysMem *m, const char *root)
{
	FILE *fp = open_at(root, "/proc/meminfo");
	char line[256], key[64];
	unsigned long long v, reclaimable = 0;

	if (fp == NULL)
		return 0;
	m->total = m->free = m->available = m->buffers = m->cached = m->shmem = 0;
	m->swapTotal = m->swapFree = 0;
	while (fgets(line, sizeof(line), fp)) {
		if (sscanf(line, "%63[^:]: %llu", key, &v) != 2)
			continue;
		if (strcmp(key, "MemTotal") == 0)
			m->total = v;
		else if (strcmp(key, "MemFree") == 0)
			m->free = v;
		else if (strcmp(key, "MemAvailable") == 0)
			m->available = v;
		else if (strcmp(key, "Buffers") == 0)
			m->buffers = v;
		else if (strcmp(key, "Cached") == 0)
			m->cached = v;
		else if (strcmp(key, "SReclaimable") == 0)
			reclaimable = v;
		else if (strcmp(key, "Shmem") == 0)
			m->shmem = v;
		else if (strcmp(key, "SwapTotal") == 0)
			m->swapTotal = v;
		else if (strcmp(key, "SwapFree") == 0)
			m->swapFree = v;
	}
	fclose(fp);
	m->cached += reclaimable;
	if (m->available == 0)	/* kernels before 3.14 */
		m->available = m->free + m->buffers + m->cached;
	m->used = m->total > m->available ? m->total - m->available : 0;
	push(m->history, m->total ? 100.0 * (double)m->used / (double)m->total : 0);
	return m->total > 0;
}

/* --- network ------------------------------------------------------------ */

static SysNetIf *net_find(SysNet *n, const char *name)
{
	int i;

	for (i = 0; i < n->n; i++)
		if (strcmp(n->ifs[i].name, name) == 0)
			return &n->ifs[i];
	if (n->n >= SYS_MAX_IFS)
		return NULL;
	memset(&n->ifs[n->n], 0, sizeof(n->ifs[0]));
	snprintf(n->ifs[n->n].name, sizeof(n->ifs[0].name), "%.31s", name);
	n->ifs[n->n].quality = -1;
	return &n->ifs[n->n++];
}

static void net_wireless(SysNet *n, const char *root)
{
	FILE *fp = open_at(root, "/proc/net/wireless");
	char line[256], name[32];
	double q;

	if (fp == NULL)
		return;
	while (fgets(line, sizeof(line), fp)) {
		int i;

		if (sscanf(line, " %31[^:]: %*s %lf", name, &q) != 2)
			continue;
		for (i = 0; i < n->n; i++)
			if (strcmp(n->ifs[i].name, name) == 0) {
				n->ifs[i].quality = (int)(q * 100 / 70 + 0.5);	/* of 70, as the drivers count */
				if (n->ifs[i].quality > 100)
					n->ifs[i].quality = 100;
			}
	}
	fclose(fp);
}

#ifdef __linux__
/* the answers of generic netlink, aligned for their headers */
typedef union {
	struct nlmsghdr h;
	unsigned char b[32768];	/* the most the kernel puts in one read of a dump */
} GenlAnswer;

/* one request to a generic netlink family, with one attribute; False: not sent */
static int genl_send(int fd, uint16_t family, uint16_t flags, uint8_t cmd, uint16_t type, const void *val,
		     int vlen, uint32_t seq)
{
	struct {
		struct nlmsghdr h;
		struct genlmsghdr g;
		unsigned char attrs[64];
	} req;
	struct nlattr *attr = (struct nlattr *)req.attrs;

	if (vlen < 0 || vlen > (int)sizeof(req.attrs) - NLA_HDRLEN)
		return 0;
	memset(&req, 0, sizeof(req));
	attr->nla_type = type;
	attr->nla_len = (uint16_t)(NLA_HDRLEN + vlen);
	memcpy(req.attrs + NLA_HDRLEN, val, (size_t)vlen);
	req.h.nlmsg_len = NLMSG_LENGTH(GENL_HDRLEN + NLA_ALIGN(attr->nla_len));
	req.h.nlmsg_type = family;
	req.h.nlmsg_flags = NLM_F_REQUEST | flags;
	req.h.nlmsg_seq = seq;
	req.g.cmd = cmd;
	req.g.version = 1;
	return send(fd, &req, req.h.nlmsg_len, 0) >= 0;
}

/* an attribute among those from p to end: its value and length; NULL: not there */
static const unsigned char *nl_attr(const unsigned char *p, const unsigned char *end, uint16_t type, int *len)
{
	while (p + NLA_HDRLEN <= end) {
		const struct nlattr *attr = (const struct nlattr *)p;

		if (attr->nla_len < NLA_HDRLEN || p + attr->nla_len > end)
			break;
		if ((attr->nla_type & NLA_TYPE_MASK) == type) {
			*len = attr->nla_len - NLA_HDRLEN;
			return p + NLA_HDRLEN;
		}
		p += NLA_ALIGN(attr->nla_len);
	}
	return NULL;
}

/* the attributes of a generic netlink message: where they start and end */
static const unsigned char *genl_attrs(const struct nlmsghdr *h, const unsigned char **end)
{
	*end = (const unsigned char *)h + h->nlmsg_len;
	return (const unsigned char *)NLMSG_DATA(h) + GENL_HDRLEN;
}

/* nl80211's family number; 0: no Wi-Fi in the kernel */
static uint16_t nl80211_family(int fd, GenlAnswer *ans)
{
	const unsigned char *p, *end, *v;
	uint16_t family = 0;
	ssize_t got;
	int len;

	if (!genl_send(fd, GENL_ID_CTRL, 0, CTRL_CMD_GETFAMILY, CTRL_ATTR_FAMILY_NAME, NL80211_GENL_NAME,
		       (int)sizeof(NL80211_GENL_NAME), 1))
		return 0;
	got = recv(fd, ans->b, sizeof(ans->b), 0);
	if (got <= 0 || !NLMSG_OK(&ans->h, (unsigned)got) || ans->h.nlmsg_type == NLMSG_ERROR)
		return 0;
	p = genl_attrs(&ans->h, &end);
	if ((v = nl_attr(p, end, CTRL_ATTR_FAMILY_ID, &len)) && len == (int)sizeof(family))
		memcpy(&family, v, sizeof(family));
	return family;
}

/* the name of the network the interface is associated with, from its scan list (as iw's link) */
static void nl80211_ssid(int fd, uint16_t family, uint32_t index, uint32_t seq, GenlAnswer *ans, SysNetIf *nif)
{
	int done = 0;

	if (!genl_send(fd, family, NLM_F_DUMP, NL80211_CMD_GET_SCAN, NL80211_ATTR_IFINDEX, &index,
		       (int)sizeof(index), seq))
		return;
	while (!done) {
		ssize_t got = recv(fd, ans->b, sizeof(ans->b), 0);
		const struct nlmsghdr *h = &ans->h;
		unsigned left = got > 0 ? (unsigned)got : 0;

		if (got <= 0)
			return;
		for (; NLMSG_OK(h, left); h = NLMSG_NEXT(h, left)) {
			const unsigned char *p, *end, *bss, *v, *ie;
			uint32_t status;
			int len, bssLen, ieLen;

			if (h->nlmsg_seq != seq)
				continue;
			if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR) {
				done = 1;
				break;
			}
			p = genl_attrs(h, &end);
			if (nif->ssid[0] || !(bss = nl_attr(p, end, NL80211_ATTR_BSS, &bssLen)))
				continue;
			v = nl_attr(bss, bss + bssLen, NL80211_BSS_STATUS, &len);
			if (v == NULL || len != (int)sizeof(status))
				continue;
			memcpy(&status, v, sizeof(status));
			if (status != NL80211_BSS_STATUS_ASSOCIATED)
				continue;
			ie = nl_attr(bss, bss + bssLen, NL80211_BSS_INFORMATION_ELEMENTS, &ieLen);
			/* the elements: id, length, value; the network's name is element 0 */
			while (ie && ieLen >= 2 && 2 + ie[1] <= ieLen) {
				if (ie[0] == 0) {
					int n = ie[1] < (int)sizeof(nif->ssid) - 1 ? ie[1] : (int)sizeof(nif->ssid) - 1;

					memcpy(nif->ssid, ie + 2, (size_t)n);
					nif->ssid[n] = 0;
					break;
				}
				ieLen -= 2 + ie[1];
				ie += 2 + ie[1];
			}
		}
	}
}

/* the Wi-Fi networks' names, from nl80211; empty while an interface is not connected */
static void net_ssids(SysNet *n)
{
	static GenlAnswer ans;
	struct timeval wait = { 1, 0 };
	uint16_t family;
	int fd, i;

	for (i = 0; i < n->n; i++)
		n->ifs[i].ssid[0] = 0;
	fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_GENERIC);
	if (fd < 0)
		return;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
	family = nl80211_family(fd, &ans);
	for (i = 0; family && i < n->n; i++) {
		uint32_t index = if_nametoindex(n->ifs[i].name);

		if (n->ifs[i].wireless && index != 0)
			nl80211_ssid(fd, family, index, (uint32_t)(2 + i), &ans, &n->ifs[i]);
	}
	close(fd);
}
#endif

/* the system's own: the Wi-Fi network's name and the addresses */
static void net_live(SysNet *n)
{
	struct ifaddrs *list, *a;
	int i;

#ifdef __linux__
	net_ssids(n);
#endif
	for (i = 0; i < n->n; i++)
		n->ifs[i].addr[0] = 0;
	if (getifaddrs(&list) != 0)
		return;
	for (a = list; a; a = a->ifa_next) {
		SysNetIf *nif = NULL;

		if (a->ifa_addr == NULL)
			continue;
		for (i = 0; i < n->n; i++)
			if (strcmp(n->ifs[i].name, a->ifa_name) == 0)
				nif = &n->ifs[i];
		if (nif == NULL)
			continue;
		/* IPv4 first; an IPv6 one only when there is no other */
		if (a->ifa_addr->sa_family == AF_INET)
			inet_ntop(AF_INET, &((struct sockaddr_in *)(void *)a->ifa_addr)->sin_addr, nif->addr,
				  sizeof(nif->addr));
		else if (a->ifa_addr->sa_family == AF_INET6 && nif->addr[0] == 0) {
			struct in6_addr *ip = &((struct sockaddr_in6 *)(void *)a->ifa_addr)->sin6_addr;

			if (!IN6_IS_ADDR_LINKLOCAL(ip))
				inet_ntop(AF_INET6, ip, nif->addr, sizeof(nif->addr));
		}
	}
	freeifaddrs(list);
}

int sys_net_read(SysNet *n, const char *root, double now)
{
	FILE *fp = open_at(root, "/proc/net/dev");
	char line[512], path[160];
	double dt = n->last > 0 ? now - n->last : 0;
	int i;

	if (fp == NULL)
		return 0;
	for (i = 0; i < n->n; i++)
		n->ifs[i].seen = 0;
	n->rxRate = n->txRate = 0;
	while (fgets(line, sizeof(line), fp)) {
		unsigned long long v[16];
		char *colon = strchr(line, ':'), *name = line;
		SysNetIf *nif;

		if (colon == NULL)
			continue;
		*colon = 0;
		while (*name == ' ')
			name++;
		if (strcmp(name, "lo") == 0)
			continue;
		if (sscanf(colon + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4],
			   &v[5], &v[6], &v[7], &v[8]) != 9)
			continue;
		nif = net_find(n, name);
		if (nif == NULL)
			continue;
		nif->seen = 1;
		if (dt > 0 && v[0] >= nif->rx && v[8] >= nif->tx && (nif->rx || nif->tx)) {
			nif->rxRate = (double)(v[0] - nif->rx) / dt;
			nif->txRate = (double)(v[8] - nif->tx) / dt;
		} else {
			nif->rxRate = nif->txRate = 0;
		}
		nif->rx = v[0];
		nif->tx = v[8];
		if (dt > 0) {
			push(nif->rxHistory, nif->rxRate);
			push(nif->txHistory, nif->txRate);
		}
		n->rxRate += nif->rxRate;
		n->txRate += nif->txRate;
		snprintf(path, sizeof(path), "/sys/class/net/%.31s/operstate", name);
		if (!read_line(root, path, nif->state, sizeof(nif->state)))
			snprintf(nif->state, sizeof(nif->state), "unknown");
		snprintf(path, sizeof(path), "/sys/class/net/%.31s/speed", name);
		nif->speed = (int)read_number(root, path, 0);
		if (nif->speed < 0)
			nif->speed = 0;
		{
			char full[600];
			struct stat st;

			snprintf(full, sizeof(full), "%s/sys/class/net/%s/wireless", root, name);
			nif->wireless = stat(full, &st) == 0;
		}
	}
	fclose(fp);
	/* the interfaces gone */
	for (i = 0; i < n->n;)
		if (!n->ifs[i].seen) {
			memmove(&n->ifs[i], &n->ifs[i + 1], sizeof(n->ifs[0]) * (size_t)(n->n - i - 1));
			n->n--;
		} else {
			i++;
		}
	net_wireless(n, root);
	n->route[0] = 0;
	fp = open_at(root, "/proc/net/route");
	if (fp) {
		char iface[32];
		unsigned long dest;

		while (fgets(line, sizeof(line), fp))
			if (sscanf(line, "%31s %lx", iface, &dest) == 2 && dest == 0) {
				snprintf(n->route, sizeof(n->route), "%s", iface);
				break;
			}
		fclose(fp);
	}
	if (root == NULL || *root == 0)
		net_live(n);
	n->last = now;
	return 1;
}

const SysNetIf *sys_net_main(const SysNet *n)
{
	const SysNetIf *best = NULL;
	int i;

	for (i = 0; i < n->n; i++)
		if (n->route[0] && strcmp(n->ifs[i].name, n->route) == 0)
			return &n->ifs[i];
	for (i = 0; i < n->n; i++)
		if (strcmp(n->ifs[i].state, "up") == 0 &&
		    (best == NULL || n->ifs[i].rx + n->ifs[i].tx > best->rx + best->tx))
			best = &n->ifs[i];
	return best ? best : n->n ? &n->ifs[0] : NULL;
}

/* --- programs ----------------------------------------------------------- */

/* a socket's inode and what it is */
typedef struct {
	unsigned long inode;
	char kind;	/* 't' TCP connected, 'l' listening, 'u' UDP */
} Sock;

static int by_inode(const void *a, const void *b)
{
	unsigned long x = ((const Sock *)a)->inode, y = ((const Sock *)b)->inode;

	return x < y ? -1 : x > y;
}

static int sockets_load(const char *root, Sock **out)
{
	static const char *const files[] = { "/proc/net/tcp", "/proc/net/tcp6", "/proc/net/udp", "/proc/net/udp6" };
	Sock *s = NULL;
	int n = 0, cap = 0, f;

	for (f = 0; f < 4; f++) {
		FILE *fp = open_at(root, files[f]);
		char line[512];

		if (fp == NULL)
			continue;
		while (fgets(line, sizeof(line), fp)) {
			unsigned st;
			unsigned long inode;

			/* sl local remote st tx:rx tr:when retrnsmt uid timeout inode */
			if (sscanf(line, " %*s %*s %*s %x %*s %*s %*s %*s %*s %lu", &st, &inode) != 2 || inode == 0)
				continue;
			if (f < 2 && st != 0x01 && st != 0x0a)
				continue;	/* TCP: only connected and listening ones */
			if (n == cap) {
				Sock *t = realloc(s, sizeof(*s) * (size_t)(cap = cap ? cap * 2 : 256));

				if (t == NULL)
					break;
				s = t;
			}
			s[n].inode = inode;
			s[n].kind = f >= 2 ? 'u' : st == 0x0a ? 'l' : 't';
			n++;
		}
		fclose(fp);
	}
	if (n)
		qsort(s, (size_t)n, sizeof(*s), by_inode);
	*out = s;
	return n;
}

static int by_pid(const void *a, const void *b)
{
	int x = ((const struct SysTicks *)a)->pid, y = ((const struct SysTicks *)b)->pid;

	return x < y ? -1 : x > y;
}

/* the program of a process: its command's base name, else the kernel's name for it */
static void program_name(const char *root, const char *pid, const char *comm, char *out, size_t size)
{
	char path[128], buf[256];
	FILE *fp;
	size_t n = 0;
	char *s, *base;

	snprintf(path, sizeof(path), "/proc/%.32s/cmdline", pid);
	fp = open_at(root, path);
	if (fp) {
		n = fread(buf, 1, sizeof(buf) - 1, fp);
		fclose(fp);
	}
	buf[n] = 0;
	/* the first word, up to a NUL or a space (programs that rewrite their arguments) */
	for (s = buf; *s && *s != ' '; s++)
		;
	*s = 0;
	base = strrchr(buf, '/');
	base = base ? base + 1 : buf;
	snprintf(out, size, "%.31s", *base ? base : comm);
}

/* a process's stat: its name, CPU ticks (utime + stime), size and resident pages; 0 when unreadable */
static int process_stat(const char *root, const char *pid, char *comm, size_t size, unsigned long long *ticks,
			unsigned long long *vsize, unsigned long long *rss)
{
	char path[128], line[1024], *lp, *rp, *tok[24];
	FILE *fp;
	int k;

	snprintf(path, sizeof(path), "/proc/%.32s/stat", pid);
	fp = open_at(root, path);
	if (fp == NULL)
		return 0;
	if (fgets(line, sizeof(line), fp) == NULL) {
		fclose(fp);
		return 0;
	}
	fclose(fp);
	/* pid (comm) state ppid ...: the name may hold spaces and parentheses */
	lp = strchr(line, '(');
	rp = strrchr(line, ')');
	if (lp == NULL || rp == NULL || rp < lp)
		return 0;
	snprintf(comm, size, "%.*s", (int)(rp - lp - 1), lp + 1);
	for (k = 0, tok[0] = strtok(rp + 1, " "); tok[k] && k < 23; tok[++k] = strtok(NULL, " "))
		;
	if (k < 22)
		return 0;
	*ticks = strtoull(tok[11], NULL, 10) + strtoull(tok[12], NULL, 10);
	*vsize = strtoull(tok[20], NULL, 10);
	*rss = strtoull(tok[21], NULL, 10);
	return 1;
}

static SysProg *prog_find(SysProcs *p, const char *name)
{
	int i;

	for (i = 0; i < p->n; i++)
		if (strcmp(p->progs[i].name, name) == 0)
			return &p->progs[i];
	if (p->n >= SYS_MAX_PROGS)
		return NULL;
	memset(&p->progs[p->n], 0, sizeof(p->progs[0]));
	snprintf(p->progs[p->n].name, sizeof(p->progs[0].name), "%.31s", name);
	return &p->progs[p->n++];
}

static void count_sockets(SysProg *g, const char *root, const char *pid, const Sock *socks, int nsocks)
{
	char dir[256], path[600], link[64];
	struct dirent *e;
	DIR *d;

	snprintf(dir, sizeof(dir), "%.200s/proc/%.32s/fd", root, pid);
	d = opendir(dir);
	if (d == NULL)
		return;	/* another user's */
	while ((e = readdir(d)) != NULL) {
		ssize_t len;
		Sock key, *hit;

		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		len = readlink(path, link, sizeof(link) - 1);
		if (len <= 8)
			continue;
		link[len] = 0;
		if (strncmp(link, "socket:[", 8) != 0)
			continue;
		key.inode = strtoul(link + 8, NULL, 10);
		hit = bsearch(&key, socks, (size_t)nsocks, sizeof(*socks), by_inode);
		if (hit == NULL)
			continue;
		if (hit->kind == 't')
			g->tcp++;
		else if (hit->kind == 'l')
			g->listen++;
		else
			g->udp++;
	}
	closedir(d);
}

int sys_procs_read(SysProcs *p, const char *root, double now, int sockets)
{
	char dir[256];
	struct dirent *e;
	DIR *d;
	struct SysTicks *ticks = NULL;
	int nticks = 0, cap = 0;
	double dt = p->last > 0 ? now - p->last : 0;
	Sock *socks = NULL;
	int nsocks = 0;

	if (p->hz == 0) {
		p->hz = sysconf(_SC_CLK_TCK);
		p->pageKb = sysconf(_SC_PAGESIZE) / 1024;
		if (p->hz <= 0)
			p->hz = 100;
		if (p->pageKb <= 0)
			p->pageKb = 4;
	}
	snprintf(dir, sizeof(dir), "%s/proc", root);
	d = opendir(dir);
	if (d == NULL)
		return 0;
	if (sockets)
		nsocks = sockets_load(root, &socks);
	p->n = 0;
	p->processes = 0;
	{
		SysMem m;

		memset(&m, 0, sizeof(m));
		if (sys_mem_read(&m, root))
			p->memTotal = m.total;
	}
	while ((e = readdir(d)) != NULL) {
		char comm[64], name[64];
		unsigned long long t, vsize, rss;
		struct SysTicks key, *was;
		SysProg *g;
		int pid;

		if (!isdigit((unsigned char)e->d_name[0]) ||
		    !process_stat(root, e->d_name, comm, sizeof(comm), &t, &vsize, &rss))
			continue;
		if (vsize == 0)
			continue;	/* a kernel thread */
		pid = atoi(e->d_name);
		p->processes++;
		if (nticks == cap) {
			struct SysTicks *n2 = realloc(ticks, sizeof(*ticks) * (size_t)(cap = cap ? cap * 2 : 512));

			if (n2 == NULL)
				break;
			ticks = n2;
		}
		ticks[nticks].pid = pid;
		ticks[nticks].ticks = t;
		nticks++;
		program_name(root, e->d_name, comm, name, sizeof(name));
		g = prog_find(p, name);
		if (g == NULL)
			continue;
		if (g->count++ == 0 || pid < g->pid)
			g->pid = pid;
		g->rss += rss * (unsigned long long)p->pageKb;
		if (dt > 0) {
			key.pid = pid;
			was = p->prev ? bsearch(&key, p->prev, (size_t)p->nprev, sizeof(*p->prev), by_pid) : NULL;
			/* one that started meanwhile: all its time is new */
			if (!was || t >= was->ticks)
				g->cpu += 100.0 * (double)(t - (was ? was->ticks : 0)) / ((double)p->hz * dt);
		}
		if (sockets)
			count_sockets(g, root, e->d_name, socks, nsocks);
	}
	closedir(d);
	free(socks);
	if (nticks)
		qsort(ticks, (size_t)nticks, sizeof(*ticks), by_pid);
	free(p->prev);
	p->prev = ticks;
	p->nprev = nticks;
	p->last = now;
	return 1;
}

static SysOrder sortOrder;

static int compare(const void *a, const void *b)
{
	const SysProg *x = a, *y = b;

	switch (sortOrder) {
	case SYS_BY_CPU:
		if (x->cpu != y->cpu)
			return x->cpu < y->cpu ? 1 : -1;
		break;
	case SYS_BY_MEM:
		break;
	case SYS_BY_NET: {
		int nx = x->tcp + x->udp + x->listen, ny = y->tcp + y->udp + y->listen;

		if (nx != ny)
			return ny - nx;
		break;
	}
	}
	if (x->rss != y->rss)
		return x->rss < y->rss ? 1 : -1;
	return strcmp(x->name, y->name);
}

void sys_procs_sort(SysProcs *p, SysOrder order)
{
	sortOrder = order;
	qsort(p->progs, (size_t)p->n, sizeof(p->progs[0]), compare);
}

void sys_procs_free(SysProcs *p)
{
	free(p->prev);
	p->prev = NULL;
	p->nprev = 0;
}

int sys_procs_signal(const char *root, const char *name, int sig)
{
	char dir[256], comm[64], prog[64];
	unsigned long long t, vsize, rss;
	struct dirent *e;
	int reached = 0, err = ESRCH;
	DIR *d;

	snprintf(dir, sizeof(dir), "%s/proc", root);
	d = opendir(dir);
	if (d == NULL)
		return -1;
	while ((e = readdir(d)) != NULL) {
		if (!isdigit((unsigned char)e->d_name[0]) ||
		    !process_stat(root, e->d_name, comm, sizeof(comm), &t, &vsize, &rss) || vsize == 0)
			continue;
		program_name(root, e->d_name, comm, prog, sizeof(prog));
		if (strcmp(prog, name) != 0)
			continue;
		if (kill((pid_t)atoi(e->d_name), sig) == 0)
			reached++;
		else if (errno != ESRCH)
			err = errno;
	}
	closedir(d);
	if (reached == 0)
		errno = err;
	return reached ? reached : -1;
}

/* --- words -------------------------------------------------------------- */

static void scaled(char *buf, size_t size, double v, const char *const *units)
{
	int u = 0;

	while (v >= 1000 && units[u + 1]) {
		v /= 1024;
		u++;
	}
	if (v < 10 && u > 0)
		snprintf(buf, size, "%.1f%s", v, units[u]);
	else
		snprintf(buf, size, "%.0f%s", v, units[u]);
}

void sys_format_kb(char *buf, size_t size, unsigned long long kb)
{
	static const char *const units[] = { "K", "M", "G", "T", NULL };

	scaled(buf, size, (double)kb, units);
}

void sys_format_bytes(char *buf, size_t size, double bytes)
{
	static const char *const units[] = { "", "K", "M", "G", "T", NULL };

	scaled(buf, size, bytes < 0 ? 0 : bytes, units);
}

void sys_format_uptime(char *buf, size_t size, double seconds)
{
	long s = (long)seconds, days = s / 86400;

	if (days > 0)
		snprintf(buf, size, "%ldD %02ld:%02ld", days, s / 3600 % 24, s / 60 % 60);
	else
		snprintf(buf, size, "%02ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
}
