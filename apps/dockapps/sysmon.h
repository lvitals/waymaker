/*
 * sysmon.h -- what someone watching the system's performance wants to know
 *
 * For waycpugraph, waymemgraph and waynetwork, their tiles and their
 * windows (as htop shows it): the use of every CPU core, its clock, the
 * load, the tasks, the temperature; memory in its parts and swap; each
 * network interface (up or down, Wi-Fi network and signal, address, link
 * speed, traffic); and the programs that use the most CPU, memory or
 * network connections.
 *
 * Read from Linux's /proc and /sys under a root directory ("" for the
 * system itself; the tests give a tree of samples). The readers keep the
 * last counters to turn them into rates: call them every interval with the
 * time now (seconds of a monotonic clock).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_SYSMON_H
#define WAYMAKER_APPS_SYSMON_H

#include <stddef.h>

#define SYS_MAX_CPUS 256
#define SYS_HISTORY 128	/* samples kept for the graphs */

/* --- CPU ---------------------------------------------------------------- */

typedef struct {
	int ncpu;
	double total;	/* % of all the CPUs, since the last read */
	double core[SYS_MAX_CPUS];	/* % of each */
	int mhz[SYS_MAX_CPUS];	/* its clock now, 0: unknown */
	double load[3];	/* 1, 5, 15 minutes */
	int running, tasks;	/* runnable, all (/proc/loadavg) */
	double uptime;	/* seconds */
	int temp;	/* the CPU's temperature in degrees Celsius, -1: unknown */
	char model[64];
	double history[SYS_HISTORY];	/* total, the newest last */
	/* the counters of the last read */
	unsigned long long prevTotal[SYS_MAX_CPUS + 1], prevIdle[SYS_MAX_CPUS + 1];
	int primed;
} SysCpu;

/* 0 when /proc/stat cannot be read */
int sys_cpu_read(SysCpu *c, const char *root);

/* --- memory --------------------------------------------------------------- */

typedef struct {
	/* kB */
	unsigned long long total, free, available, buffers, cached, shmem, swapTotal, swapFree;
	unsigned long long used;	/* total - available: what programs hold */
	double history[SYS_HISTORY];	/* % used, the newest last */
} SysMem;

int sys_mem_read(SysMem *m, const char *root);

/* --- network --------------------------------------------------------------- */

#define SYS_MAX_IFS 16

typedef struct {
	char name[32];
	char state[16];	/* "up", "down", "dormant"... (operstate) */
	int wireless;
	char ssid[33];	/* the Wi-Fi network, when known */
	int quality;	/* the Wi-Fi link's quality in %, -1: unknown */
	char addr[48];	/* its IPv4 address, or IPv6 */
	int speed;	/* link speed in Mb/s, 0: unknown */
	unsigned long long rx, tx;	/* bytes since boot */
	double rxRate, txRate;	/* bytes a second */
	double rxHistory[SYS_HISTORY], txHistory[SYS_HISTORY];
	int seen;
} SysNetIf;

typedef struct {
	int n;
	SysNetIf ifs[SYS_MAX_IFS];	/* not the loopback */
	char route[32];	/* the interface of the default route */
	double rxRate, txRate;	/* all of them */
	double last;	/* time of the last read */
} SysNet;

int sys_net_read(SysNet *n, const char *root, double now);
/* the interface of the default route, else the busiest one that is up; NULL: none */
const SysNetIf *sys_net_main(const SysNet *n);

/* --- programs ----------------------------------------------------------- */

#define SYS_MAX_PROGS 512

typedef struct {
	char name[32];	/* the program (its command's base name) */
	int count;	/* its processes */
	int pid;	/* the first of them (the lowest PID) */
	double cpu;	/* % of one CPU, all its processes */
	unsigned long long rss;	/* kB in memory */
	int tcp, udp, listen;	/* its sockets: connected TCP, UDP, listening */
} SysProg;

typedef enum { SYS_BY_CPU, SYS_BY_MEM, SYS_BY_NET } SysOrder;

typedef struct {
	int n;
	SysProg progs[SYS_MAX_PROGS];
	int processes;
	unsigned long long memTotal;	/* kB of RAM, for the share each program holds */
	/* each process's CPU ticks at the last read */
	struct SysTicks {
		int pid;
		unsigned long long ticks;
	} *prev;
	int nprev;
	double last;
	long hz, pageKb;
} SysProcs;

/* sockets: also count each program's network connections (slower) */
int sys_procs_read(SysProcs *p, const char *root, double now, int sockets);
void sys_procs_sort(SysProcs *p, SysOrder order);
void sys_procs_free(SysProcs *p);
/* sends sig to every process of the program name (named as sys_procs_read names them); the
 * processes it reached, -1 with errno when none (EPERM: another user's, ESRCH: none left) */
int sys_procs_signal(const char *root, const char *name, int sig);

/* --- words -------------------------------------------------------------- */

/* kB as "512K", "1.5M", "15.6G", "1.02T" */
void sys_format_kb(char *buf, size_t size, unsigned long long kb);
/* bytes (a second) as "0", "340", "12K", "1.2M", "45M", "1.1G" */
void sys_format_bytes(char *buf, size_t size, double bytes);
/* seconds as "3D 04:12" or "04:12:30" */
void sys_format_uptime(char *buf, size_t size, double seconds);
/* the time of a monotonic clock, in seconds */
double sys_now(void);

#endif
