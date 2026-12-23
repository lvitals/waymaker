/*
 * test_sysmon.c -- CPU, memory, network and programs from a /proc and
 * /sys of samples, and the pictures drawn from them
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../monface.h"
#include "../sysmon.h"
#include "../clockface.h"
#include "test.h"

#include <ftw.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static char root[64];

/* a file of the tree, its directories made */
static void put(const char *path, const char *text)
{
	char full[512], *s;
	FILE *fp;

	snprintf(full, sizeof(full), "%s%s", root, path);
	for (s = full + strlen(root) + 1; (s = strchr(s, '/')) != NULL; s++) {
		*s = 0;
		mkdir(full, 0700);
		*s = '/';
	}
	fp = fopen(full, "w");
	if (fp) {
		fputs(text, fp);
		fclose(fp);
	}
}

static int drop(const char *path, const struct stat *st, int flag, struct FTW *ftw)
{
	(void)st;
	(void)flag;
	(void)ftw;
	return remove(path);
}

static void testCpu(void)
{
	static SysCpu c;

	put("/proc/stat", "cpu  100 0 100 800 0 0 0 0 0 0\n"
			  "cpu0 50 0 50 400 0 0 0 0 0 0\n"
			  "cpu1 50 0 50 400 0 0 0 0 0 0\n"
			  "intr 1 2 3\n");
	put("/proc/loadavg", "1.50 0.75 0.25 3/412 9999\n");
	put("/proc/uptime", "93784.12 100.0\n");
	put("/proc/cpuinfo", "processor\t: 0\nmodel name\t: Test CPU 9000\n");
	put("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", "2400000\n");
	put("/sys/class/hwmon/hwmon0/name", "acpitz\n");
	put("/sys/class/hwmon/hwmon0/temp1_input", "40000\n");
	put("/sys/class/hwmon/hwmon1/name", "coretemp\n");
	put("/sys/class/hwmon/hwmon1/temp1_input", "57000\n");
	CHECK(sys_cpu_read(&c, root));
	CHECK_INT(c.ncpu, 2);
	CHECK_INT((int)c.total, 0);	/* primed only */
	/* cpu0 all busy, cpu1 half */
	put("/proc/stat", "cpu  250 0 100 850 0 0 0 0 0 0\n"
			  "cpu0 150 0 50 400 0 0 0 0 0 0\n"
			  "cpu1 100 0 50 450 0 0 0 0 0 0\n");
	CHECK(sys_cpu_read(&c, root));
	CHECK_INT((int)(c.core[0] + 0.5), 100);
	CHECK_INT((int)(c.core[1] + 0.5), 50);
	CHECK_INT((int)(c.total + 0.5), 75);
	CHECK_INT((int)(c.history[SYS_HISTORY - 1] + 0.5), 75);
	CHECK_INT(c.mhz[0], 2400);
	CHECK_INT(c.mhz[1], 0);
	CHECK_INT(c.running, 3);
	CHECK_INT(c.tasks, 412);
	CHECK((int)(c.load[0] * 100 + 0.5) == 150);
	CHECK_INT(c.temp, 57);	/* coretemp before the ACPI zone */
	CHECK(strcmp(c.model, "Test CPU 9000") == 0);
	CHECK_INT((int)c.uptime, 93784);
}

static void testMem(void)
{
	static SysMem m;

	put("/proc/meminfo", "MemTotal:       16000000 kB\nMemFree:         2000000 kB\n"
			     "MemAvailable:    8000000 kB\nBuffers:          500000 kB\nCached:          4000000 kB\n"
			     "SReclaimable:     500000 kB\nShmem:            300000 kB\n"
			     "SwapTotal:       8000000 kB\nSwapFree:        6000000 kB\n");
	CHECK(sys_mem_read(&m, root));
	CHECK(m.total == 16000000ULL);
	CHECK(m.used == 8000000ULL);
	CHECK(m.cached == 4500000ULL);
	CHECK(m.swapTotal - m.swapFree == 2000000ULL);
	CHECK_INT((int)m.history[SYS_HISTORY - 1], 50);
}

static void testNet(void)
{
	static SysNet n;
	const SysNetIf *main;

	put("/proc/net/dev", "Inter-|   Receive\n face |bytes\n"
			     "    lo: 999 1 0 0 0 0 0 0 999 1 0 0 0 0 0 0\n"
			     "  eth0: 1000 10 0 0 0 0 0 0 500 5 0 0 0 0 0 0\n"
			     " wlan0: 5000 10 0 0 0 0 0 0 100 5 0 0 0 0 0 0\n");
	put("/sys/class/net/eth0/operstate", "down\n");
	put("/sys/class/net/eth0/speed", "-1\n");
	put("/sys/class/net/wlan0/operstate", "up\n");
	put("/sys/class/net/wlan0/wireless/x", "");
	put("/proc/net/wireless", "Inter-| sta-|   Quality\n face | tus | link level noise\n"
				  " wlan0: 0000   35.  -60.  -256        0      0      0      0      0        0\n");
	put("/proc/net/route", "Iface\tDestination\tGateway\n"
			       "wlan0\t0000A8C0\t00000000\n"
			       "wlan0\t00000000\t0100A8C0\n");
	CHECK(sys_net_read(&n, root, 10.0));
	CHECK_INT(n.n, 2);	/* not the loopback */
	put("/proc/net/dev", "  eth0: 1000 10 0 0 0 0 0 0 500 5 0 0 0 0 0 0\n"
			     " wlan0: 9000 10 0 0 0 0 0 0 1100 5 0 0 0 0 0 0\n");
	CHECK(sys_net_read(&n, root, 12.0));
	main = sys_net_main(&n);
	CHECK(main != NULL && strcmp(main->name, "wlan0") == 0);
	if (main) {
		CHECK_INT((int)main->rxRate, 2000);
		CHECK_INT((int)main->txRate, 500);
		CHECK(main->wireless);
		CHECK_INT(main->quality, 50);
		CHECK(strcmp(main->state, "up") == 0);
	}
	CHECK(strcmp(n.route, "wlan0") == 0);
	CHECK_INT((int)n.rxRate, 2000);
	CHECK(!n.ifs[0].wireless && n.ifs[0].speed == 0);
}

static void testProcs(void)
{
	static SysProcs p;
	long hz = sysconf(_SC_CLK_TCK), page = sysconf(_SC_PAGESIZE) / 1024;
	char stat[256], path[512];
	int i;

	put("/proc/100/stat", "100 (firefox) S 1 1 1 0 -1 0 0 0 0 0 100 0 0 0 20 0 1 0 1 100000 1000 0\n");
	put("/proc/100/cmdline", "/usr/lib/firefox/firefox\0-new-window");
	put("/proc/101/stat", "101 (Isolated Web Co) S 100 1 1 0 -1 0 0 0 0 0 50 0 0 0 20 0 1 0 1 100000 500 0\n");
	put("/proc/101/cmdline", "/usr/lib/firefox/firefox\0-contentproc");
	put("/proc/2/stat", "2 (kthreadd) S 0 0 0 0 -1 0 0 0 0 0 999 0 0 0 20 0 1 0 1 0 0 0\n");
	put("/proc/200/stat", "200 (bash) S 1 1 1 0 -1 0 0 0 0 0 10 0 0 0 20 0 1 0 1 100000 100 0\n");
	put("/proc/net/tcp", "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
			     "   0: 0100007F:0277 00000000:0000 0A 00000000:00000000 00:00000000 00000000     0        0 556 1\n"
			     "   1: 0100007F:9999 0200007F:01BB 01 00000000:00000000 00:00000000 00000000  1000        0 555 1\n");
	snprintf(path, sizeof(path), "%s/proc/100/fd", root);
	mkdir(path, 0700);
	snprintf(path, sizeof(path), "%s/proc/100/fd/3", root);
	CHECK(symlink("socket:[555]", path) == 0);
	snprintf(path, sizeof(path), "%s/proc/100/fd/4", root);
	CHECK(symlink("/dev/null", path) == 0);
	CHECK(sys_procs_read(&p, root, 100.0, 1));
	CHECK_INT(p.processes, 3);	/* not the kernel thread */
	CHECK_INT(p.n, 2);
	/* a second later firefox used hz ticks: one CPU, all of it */
	snprintf(stat, sizeof(stat), "100 (firefox) S 1 1 1 0 -1 0 0 0 0 0 %ld 0 0 0 20 0 1 0 1 100000 1000 0\n",
		 100 + hz);
	put("/proc/100/stat", stat);
	CHECK(sys_procs_read(&p, root, 101.0, 1));
	sys_procs_sort(&p, SYS_BY_CPU);
	CHECK(strcmp(p.progs[0].name, "firefox") == 0);
	CHECK_INT(p.progs[0].count, 2);
	CHECK_INT(p.progs[0].pid, 100);
	CHECK_INT((int)(p.progs[0].cpu + 0.5), 100);
	CHECK(p.progs[0].rss == (unsigned long long)(1500 * page));
	CHECK_INT(p.progs[0].tcp, 1);
	CHECK_INT(p.progs[0].listen, 0);
	sys_procs_sort(&p, SYS_BY_MEM);
	CHECK(strcmp(p.progs[0].name, "firefox") == 0 && strcmp(p.progs[1].name, "bash") == 0);
	for (i = 0; i < p.n; i++)
		if (strcmp(p.progs[i].name, "bash") == 0)
			CHECK_INT((int)p.progs[i].cpu, 0);
	sys_procs_free(&p);
}

static void testWords(void)
{
	char b[32];

	sys_format_kb(b, sizeof(b), 512);
	CHECK(strcmp(b, "512K") == 0);
	sys_format_kb(b, sizeof(b), 1536);
	CHECK(strcmp(b, "1.5M") == 0);
	sys_format_kb(b, sizeof(b), 16000000);
	CHECK(strcmp(b, "15G") == 0);
	sys_format_bytes(b, sizeof(b), 340);
	CHECK(strcmp(b, "340") == 0);
	sys_format_bytes(b, sizeof(b), 1258291);
	CHECK(strcmp(b, "1.2M") == 0);
	sys_format_uptime(b, sizeof(b), 93784);
	CHECK(strcmp(b, "1D 02:03") == 0);
	sys_format_uptime(b, sizeof(b), 3723);
	CHECK(strcmp(b, "01:02:03") == 0);
	CHECK(mon_level_color(10) == CLOCK_COLOR_LED);
	CHECK(mon_level_color(70) != CLOCK_COLOR_LED);
}

/* something lit where the numbers go */
static int lit(const Canvas *cv, int x0, int y0, int x1, int y1)
{
	int x, y, n = 0;

	for (y = y0; y < y1; y++)
		for (x = x0; x < x1; x++)
			if ((canvas_get(cv, x, y) & 0xff) >= 0x90)	/* lit: the cyan's blue, not the dim one's */
				n++;
	return n;
}

/* the mean of the k x k pixels of big at x, y, channel shift */
static int block_mean(const Canvas *big, int x, int y, int k, int shift)
{
	int i, j, sum = 0;

	for (j = 0; j < k; j++)
		for (i = 0; i < k; i++)
			sum += (int)(canvas_get(big, x * k + i, y * k + j) >> shift & 0xff);
	return sum / (k * k);
}

/*
 * A smaller IconSize gives the tiles the same picture smaller, both ways by
 * the same factor: the tile drawn twice as large, each 2 x 2 block averaged,
 * is the tile at its own size (a layout in fixed pixels squeezed the display
 * below 52 pixels).
 */
static void testTilesProportional(void)
{
	static SysCpu c;
	static SysMem m;
	Canvas *small = canvas_create(30, 30), *big = canvas_create(60, 60), *wide = canvas_create(50, 30);
	int kind, x, y, s, worst = 0, d;

	c.ncpu = 4;
	c.total = 42;
	for (x = 0; x < 4; x++)
		c.core[x] = 20 * x;
	m.total = 16000000;
	m.used = 7000000;
	for (kind = 0; kind < 2; kind++) {
		canvas_clear(small, 0);
		canvas_clear(big, 0);
		if (kind == 0) {
			monface_cpu_tile(small, &c);
			monface_cpu_tile(big, &c);
		} else {
			monface_mem_tile(small, &m);
			monface_mem_tile(big, &m);
		}
		for (y = 0; y < 30; y++)
			for (x = 0; x < 30; x++)
				for (s = 0; s < 24; s += 8) {
					d = abs(block_mean(big, x, y, 2, s) - (int)(canvas_get(small, x, y) >> s & 0xff));
					worst = d > worst ? d : worst;
				}
		CHECK(worst < 96);	/* edges anti-aliased apart, the same layout */
		/* the scale is the drawing's own again */
		CHECK(small->scale == 0 && big->scale == 0);
	}
	/* not square: the square tile centred, its percentage display at the bottom */
	canvas_clear(wide, 0);
	monface_cpu_tile(wide, &c);
	CHECK(wide->scale == 0);
	canvas_destroy(small);
	canvas_destroy(big);
	canvas_destroy(wide);
}

static void testPictures(void)
{
	static SysCpu c;
	static SysMem m;
	static SysNet n;
	static SysProcs p;
	Canvas *tile = canvas_create(56, 56), *win;

	sys_cpu_read(&c, root);
	sys_mem_read(&m, root);
	sys_net_read(&n, root, 13.0);
	sys_procs_read(&p, root, 102.0, 1);
	c.total = 30;
	monface_cpu_tile(tile, &c);
	CHECK(lit(tile, 0, 41, 56, 56) > 20);	/* "30%" */
	monface_mem_tile(tile, &m);
	CHECK(lit(tile, 0, 2, 56, 20) > 10);	/* "7.6G" */	/* the bars */
	monface_net_tile(tile, &n);
	CHECK(lit(tile, 0, 41, 56, 56) > 20);	/* "WLAN0" */
	win = canvas_create(MON_WINDOW_WIDTH, monface_cpu_height(&c));
	monface_cpu_window(win, &c, &p);
	CHECK(lit(win, 0, 0, MON_WINDOW_WIDTH, 60) > 50);
	canvas_destroy(win);
	win = canvas_create(MON_WINDOW_WIDTH, monface_mem_height());
	monface_mem_window(win, &m, &p);
	CHECK(lit(win, 0, 0, MON_WINDOW_WIDTH, 40) > 50);
	canvas_destroy(win);
	win = canvas_create(MON_WINDOW_WIDTH, monface_net_height(2));
	monface_net_window(win, &n, &p);
	CHECK(lit(win, 0, 40, MON_WINDOW_WIDTH, 100) > 50);
	canvas_destroy(win);
	canvas_destroy(tile);
	sys_procs_free(&p);
}

/* more programs than the panel holds: the list scrolls, from the first to the last that fills it */
static void testProgramList(void)
{
	static SysMem m;
	static SysProcs p;
	const MonList *l;
	Canvas *win = canvas_create(MON_WINDOW_WIDTH, monface_mem_height());
	int i;

	m.total = 1000000;
	p.n = 40;
	for (i = 0; i < p.n; i++)
		snprintf(p.progs[i].name, sizeof(p.progs[i].name), "P%d", i);
	monface_programs_scroll(0);
	monface_mem_window(win, &m, &p);
	l = monface_programs();
	CHECK_INT(l->first, 0);
	CHECK_INT(l->total, 40);
	CHECK_INT(l->visible, MON_PROGRAM_ROWS);
	CHECK(l->y > 0 && l->y + l->height <= monface_mem_height() + 0.5);
	monface_programs_scroll(10);
	monface_mem_window(win, &m, &p);
	CHECK_INT(monface_programs()->first, 10);
	monface_programs_scroll(1000);	/* past the end: the last rows fill the panel */
	monface_mem_window(win, &m, &p);
	CHECK_INT(monface_programs()->first, 40 - MON_PROGRAM_ROWS);
	monface_programs_scroll(0);
	canvas_destroy(win);
}

/* a program chosen by a click on its row, lit there; the question before it is killed and its buttons */
static void testProgramChoose(void)
{
	static SysMem m;
	static SysProcs p;
	const MonList *l;
	Canvas *win = canvas_create(MON_WINDOW_WIDTH, monface_mem_height());
	double cx, rowY;
	int i, yes, no;

	m.total = 1000000;
	p.n = 20;
	for (i = 0; i < p.n; i++)
		snprintf(p.progs[i].name, sizeof(p.progs[i].name), "P%d", i);
	monface_programs_scroll(5);
	monface_programs_choose(NULL);
	monface_mem_window(win, &m, &p);
	l = monface_programs();
	cx = l->x + l->width / 2;
	/* the middle of the first row: the heading's baseline 14 into the panel, the row from 3 below it */
	rowY = l->y + 14 + 3 + 7;
	CHECK_INT(monface_program_at(cx, rowY), 5);
	CHECK_INT(monface_program_at(cx, rowY + 15), 6);
	CHECK_INT(monface_program_at(cx, l->y + 2), -1);	/* the heading */
	CHECK_INT(monface_program_at(1, rowY), -1);	/* left of the panel */
	monface_programs_choose("P6");
	CHECK(strcmp(monface_programs_chosen(), "P6") == 0);
	monface_mem_window(win, &m, &p);
	CHECK(canvas_get(win, (int)l->x + 6, (int)(rowY + 15)) != canvas_get(win, (int)l->x + 6, (int)rowY));
	monface_kill_dialog(win, "P6", 1234, 3, 0, NULL);
	yes = monface_kill_button_at(MON_WINDOW_WIDTH / 2.0 - 65, monface_mem_height() / 2.0 + 68 - 29);
	no = monface_kill_button_at(MON_WINDOW_WIDTH / 2.0 + 65, monface_mem_height() / 2.0 + 68 - 29);
	CHECK_INT(yes, 0);
	CHECK_INT(no, 1);
	CHECK_INT(monface_kill_button_at(MON_WINDOW_WIDTH / 2.0, monface_mem_height() / 2.0 + 68 - 29), -1);
	CHECK(lit(win, MON_WINDOW_WIDTH / 2 - 190, monface_mem_height() / 2 - 40, MON_WINDOW_WIDTH / 2 + 190,
		  monface_mem_height() / 2) > 50);	/* the signal and the PID */
	monface_programs_choose(NULL);
	monface_programs_scroll(0);
	canvas_destroy(win);
}

/* a signal to every process of a program, named as the list names it: a child of the test's own */
static void testProgramSignal(void)
{
	char path[64], stat[256];
	pid_t child = fork();
	int status = 0;

	if (child == 0) {
		pause();
		_exit(0);
	}
	CHECK(child > 0);
	if (child <= 0)
		return;
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)child);
	snprintf(stat, sizeof(stat), "%d (waymaker-test) S 1 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 1 100000 10 0\n",
		 (int)child);
	put(path, stat);
	snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)child);
	put(path, "/tmp/waymaker-test");
	CHECK_INT(sys_procs_signal(root, "no-such-program", SIGKILL), -1);
	CHECK_INT(sys_procs_signal(root, "waymaker-test", SIGKILL), 1);
	CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
}

#ifdef __FreeBSD__
/* the system itself on FreeBSD: sysctl, getifaddrs, the processes (no /proc there) */
static void testFreeBSD(void)
{
	static SysCpu c;
	static SysMem m;
	static SysNet n;
	static SysProcs p;
	int i, self = 0;

	CHECK(sys_cpu_read(&c, ""));
	CHECK(sys_cpu_read(&c, ""));
	CHECK(c.ncpu > 0 && c.ncpu <= SYS_MAX_CPUS);
	CHECK(c.total >= 0 && c.total <= 100);
	CHECK(c.uptime > 0 && c.tasks > 0 && c.model[0]);
	CHECK(sys_mem_read(&m, ""));
	CHECK(m.total > 0 && m.used <= m.total && m.available <= m.total && m.swapFree <= m.swapTotal);
	CHECK(sys_net_read(&n, "", sys_now()));
	for (i = 0; i < n.n; i++)
		CHECK(strncmp(n.ifs[i].name, "lo", 2) != 0);	/* the loopback left out */
	CHECK(sys_procs_read(&p, "", sys_now(), 1));
	CHECK(p.processes > 0 && p.memTotal == m.total);
	/* this test among them, by its own name */
	for (i = 0; i < p.n; i++)
		self |= strcmp(p.progs[i].name, "test_sysmon") == 0;
	CHECK(self);
	CHECK(sys_procs_signal("", "test_sysmon", 0) >= 1);
	sys_procs_free(&p);
}
#endif

int main(void)
{
	snprintf(root, sizeof(root), "/tmp/test-sysmon-XXXXXX");
	if (mkdtemp(root) == NULL) {
		perror("mkdtemp");
		return 1;
	}
	RUN(testCpu);
	RUN(testMem);
	RUN(testNet);
	RUN(testProcs);
	RUN(testWords);
	RUN(testPictures);
	RUN(testTilesProportional);
	RUN(testProgramList);
#ifdef __FreeBSD__
	RUN(testFreeBSD);
#endif
	RUN(testProgramChoose);
	RUN(testProgramSignal);
	nftw(root, drop, 16, FTW_DEPTH | FTW_PHYS);
	return testsDone();
}
