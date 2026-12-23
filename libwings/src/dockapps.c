/*
 * dockapps.c -- the dockapps of Waymaker, and what this computer has for them (WDockApps.h)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WINGsP.h"
#include "WINGs/WDockApps.h"
#include "WINGs/WDesktop.h"
#include "WINGs/WCmdRun.h"
#include "WINGs/WPowerSupply.h"
#include "WINGs/WNetConf.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

static const char *sysroot = "";	/* tests: a directory standing for / */
static const char *searchPath;	/* tests: PATH; NULL: the environment's */

void W_SetDockAppsRoot(const char *root, const char *path)
{
	sysroot = root ? root : "";
	searchPath = path;
}

/* what wayclock shows (View in WayClock) */
static const WMDockAppFace clockFaces[] = {
	{ "Both", N_("Dial and time") },
	{ "Dial", N_("Dial") },
	{ "Minimal", N_("Clean dial") },
	{ "Digits", N_("Time") },
	{ "DigitsSeconds", N_("Time with seconds") },
	{ "Date", N_("Time and date") },
};

static const WMDockAppInfo apps[] = {
	{ "wayclock", N_("Clock"), N_("A dial and the time in large digits; a click changes what it shows."),
	  "wayclock", WMNeedNothing, NULL, False, "WayClock", WMDockLookColors | WMDockLookDigits, "View", clockFaces,
	  sizeof(clockFaces) / sizeof(clockFaces[0]) },
	{ "waycalendar", N_("Calendar"), N_("The day and the month; a click opens the month."), "waycalendar",
	  WMNeedNothing, NULL, False, "WayCalendar", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
	{ "waycpugraph", N_("Processor"),
	  N_("The use of the processor and of each core; a click opens the programs using the most."),
	  "waycpugraph", WMNeedProc, NULL, False, "WayCPUGraph", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
	{ "waymemgraph", N_("Memory"),
	  N_("The memory and the swap in use; a click opens every part and the programs holding the most."),
	  "waymemgraph", WMNeedProc, NULL, False, "WayMemGraph", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
	{ "waynetwork", N_("Network"),
	  N_("What is received and sent; a click opens the interfaces, the middle button the Network Settings."),
	  "waynetwork", WMNeedProc, NULL, False, "WayNetwork", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
	{ "waybattery", N_("Battery"), N_("The charge, charging or not, and the time left."), "waybattery",
	  WMNeedBattery, NULL, False, "WayBattery", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
	{ "wayaudio", N_("Sound"), N_("The volume of the output and the input; a click opens the mixer."),
	  "wayaudio", WMNeedSoundServer, NULL, False, "WayAudio", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
	{ "waybluetooth", N_("Bluetooth"),
	  N_("Bluetooth on or off and the device connected; a click opens the Bluetooth Settings."), "waybluetooth",
	  WMNeedBluetooth, NULL, False, "WayBluetooth", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
	{ "wayeyes", N_("Eyes"), N_("Two eyes that follow the pointer across the screen."), "wayeyes",
	  WMNeedNothing, NULL, False, NULL, 0, NULL, NULL, 0 },
	{ "waymatrix", N_("Matrix"), N_("A rain of glyphs; a double click fills the screen with it."),
	  "waymatrix", WMNeedNothing, NULL, False, "WayMatrix", WMDockLookColors | WMDockLookDigits, NULL, NULL, 0 },
};
#define NAPPS ((int)(sizeof(apps) / sizeof(apps[0])))

/* --- the dockapps folder: waymaker/dockapps of the XDG data directories ------------- */

#define MAX_EXTERNAL 64

typedef struct {
	WMDockAppInfo info;
	char *strings[6];	/* what info points to */
} External;

static External external[MAX_EXTERNAL];
static int nexternal = -1;	/* -1: not read yet */

static void programOf(const char *command, char *out, size_t size);

static void freeExternal(void)
{
	int i, j;

	for (i = 0; i < nexternal; i++) {
		for (j = 0; j < 6; j++)
			wfree(external[i].strings[j]);
	}
	memset(external, 0, sizeof(external));
	nexternal = 0;
}

static WMDockAppNeed needOf(const char *s)
{
	if (s == NULL)
		return WMNeedNothing;
	if (strcasecmp(s, "proc") == 0)
		return WMNeedProc;
	if (strcasecmp(s, "battery") == 0)
		return WMNeedBattery;
	if (strcasecmp(s, "sound") == 0)
		return WMNeedSoundServer;
	if (strcasecmp(s, "bluetooth") == 0)
		return WMNeedBluetooth;
	return WMNeedNothing;
}

static Bool knownProgram(const char *program)
{
	int i;

	for (i = 0; i < NAPPS; i++)
		if (strcmp(apps[i].program, program) == 0)
			return True;
	for (i = 0; i < nexternal; i++)
		if (strcmp(external[i].info.program, program) == 0)
			return True;
	return False;
}

static void readExternal(const char *path)
{
	WMKeyFile *kf = WMReadKeyFile(path);
	const char *g = "Desktop Entry", *exec, *title, *comment, *icon;
	char program[128];
	External *e;

	if (kf == NULL)
		return;
	exec = WMKeyFileString(kf, g, "Exec");
	programOf(exec, program, sizeof(program));
	if (exec == NULL || program[0] == 0 || WMKeyFileBool(kf, g, "Hidden", False) || knownProgram(program) ||
	    nexternal >= MAX_EXTERNAL) {
		WMFreeKeyFile(kf);
		return;
	}
	title = WMKeyFileLocaleString(kf, g, "Name");
	comment = WMKeyFileLocaleString(kf, g, "Comment");
	icon = WMKeyFileString(kf, g, "Icon");
	e = &external[nexternal++];
	e->strings[0] = wstrdup(program);
	e->strings[1] = wstrdup(title && *title ? title : program);
	e->strings[2] = wstrdup(comment && *comment ? comment : e->strings[1]);
	e->strings[3] = wstrdup(icon && *icon ? icon : program);
	e->strings[4] = wstrdup(exec);
	e->info.program = e->strings[0];
	e->info.title = e->strings[1];
	e->info.description = e->strings[2];
	e->info.icon = e->strings[3];
	e->info.command = e->strings[4];
	e->info.need = needOf(WMKeyFileString(kf, g, "X-Waymaker-Needs"));
	e->info.external = True;
	{
		const char *domain = WMKeyFileString(kf, g, "X-Waymaker-Domain"), *looks = WMKeyFileString(kf, g, "X-Waymaker-Looks");

		if (domain && *domain) {
			e->strings[5] = wstrdup(domain);
			e->info.domain = e->strings[5];
			e->info.looks = (looks && strstr(looks, "colors") ? WMDockLookColors : 0) |
					(looks && strstr(looks, "digits") ? WMDockLookDigits : 0);
		}
	}
	WMFreeKeyFile(kf);
}

/* the .desktop files of dir/waymaker/dockapps, in the order of their names */
static int byName(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void scanDir(const char *base, char **hidden, int *nhidden)
{
	char dir[1024], path[1400], *names[MAX_EXTERNAL];
	int n = 0, i, j;
	DIR *d;
	struct dirent *e;

	if (base == NULL || *base == 0)
		return;
	snprintf(dir, sizeof(dir), "%s/waymaker/dockapps", base);
	if ((d = opendir(dir)) == NULL)
		return;
	while ((e = readdir(d)) != NULL && n < MAX_EXTERNAL) {
		size_t len = strlen(e->d_name);

		if (e->d_name[0] != '.' && len > 8 && strcmp(e->d_name + len - 8, ".desktop") == 0)
			names[n++] = wstrdup(e->d_name);
	}
	closedir(d);
	qsort(names, (size_t)n, sizeof(names[0]), byName);
	for (i = 0; i < n; i++) {
		Bool seen = False;

		/* a file of that name read in a directory before this one hides it */
		for (j = 0; j < *nhidden; j++)
			if (strcmp(hidden[j], names[i]) == 0)
				seen = True;
		if (!seen) {
			snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
			readExternal(path);
			if (*nhidden < MAX_EXTERNAL * 4)
				hidden[(*nhidden)++] = names[i];
			else
				wfree(names[i]);
		} else {
			wfree(names[i]);
		}
	}
}

void WMRescanDockApps(void)
{
	WMArray *dirs = wxdgsearchpath(WXDGData, NULL);
	char *hidden[MAX_EXTERNAL * 4];
	int nhidden = 0, i;

	freeExternal();
	/* the user's first: what it hides stays hidden in the folders after it */
	for (i = 0; i < (int)WMGetArrayItemCount(dirs); i++)
		scanDir(WMGetFromArray(dirs, i), hidden, &nhidden);
	WMFreeArray(dirs);
	for (i = 0; i < nhidden; i++)
		wfree(hidden[i]);
}

static void readExternalOnce(void)
{
	if (nexternal < 0)
		WMRescanDockApps();
}

int WMDockAppCount(void)
{
	readExternalOnce();
	return NAPPS + nexternal;
}

const WMDockAppInfo *WMDockAppAt(int index)
{
	readExternalOnce();
	if (index >= 0 && index < NAPPS)
		return &apps[index];
	index -= NAPPS;
	return index >= 0 && index < nexternal ? &external[index].info : NULL;
}

/* the program of a command: its first word, without its directory */
static void programOf(const char *command, char *out, size_t size)
{
	const char *p = command ? command : "", *q;
	size_t n;

	while (*p == ' ' || *p == '\t')
		p++;
	n = strcspn(p, " \t");
	for (q = p; q < p + n; q++)
		if (*q == '/')
			command = q + 1;	/* after the last slash of the word */
	if (command > p && command <= p + n) {
		n -= (size_t)(command - p);
		p = command;
	}
	if (n >= size)
		n = size - 1;
	memcpy(out, p, n);
	out[n] = 0;
}

const WMDockAppInfo *WMDockAppFind(const char *command)
{
	char program[128];
	int i;

	programOf(command, program, sizeof(program));
	/* waynetwork was waynetgraph: docks that keep the old command */
	if (strcmp(program, "waynetgraph") == 0)
		strcpy(program, "waynetwork");
	for (i = 0; i < NAPPS; i++)
		if (strcmp(apps[i].program, program) == 0)
			return &apps[i];
	readExternalOnce();
	for (i = 0; i < nexternal; i++)
		if (strcmp(external[i].info.program, program) == 0)
			return &external[i].info;
	return NULL;
}

static Bool exists(const char *path)
{
	char file[1024];

	snprintf(file, sizeof(file), "%s%s", sysroot, path);
	return access(file, F_OK) == 0;
}

/* a program in PATH (an absolute one as it is) */
static Bool hasProgram(const char *name)
{
	const char *path = searchPath ? searchPath : getenv("PATH"), *p;
	char file[1024];

	if (name == NULL || *name == 0)
		return False;
	if (strchr(name, '/'))
		return access(name, X_OK) == 0;
	for (p = path; p && *p;) {
		const char *end = strchr(p, ':');
		size_t n = end ? (size_t)(end - p) : strlen(p);

		if (n > 0 && n < 800) {
			snprintf(file, sizeof(file), "%s%.*s/%s", sysroot, (int)n, p, name);
			if (access(file, X_OK) == 0)
				return True;
		}
		if (end == NULL)
			break;
		p = end + 1;
	}
	return False;
}

Bool WMProgramInstalled(const char *command)
{
	char program[256];

	if (command && strchr(command, '/') && command[0] == '/') {
		size_t n = strcspn(command, " \t");

		snprintf(program, sizeof(program), "%.*s", (int)(n < sizeof(program) ? n : sizeof(program) - 1),
			 command);
		return access(program, X_OK) == 0;
	}
	programOf(command, program, sizeof(program));
	return hasProgram(program);
}

/* the first line of a small file of /sys, without its newline */
static Bool readLine(const char *path, char *out, size_t size)
{
	char file[1024];
	FILE *f;

	snprintf(file, sizeof(file), "%s%s", sysroot, path);
	if ((f = fopen(file, "r")) == NULL)
		return False;
	if (fgets(out, (int)size, f) == NULL)
		out[0] = 0;
	fclose(f);
	out[strcspn(out, "\n")] = 0;
	return True;
}

Bool WMHasBattery(void)
{
	char dir[1024], path[1200], value[64];
	DIR *d;
	struct dirent *e;
	Bool found = False;

	snprintf(dir, sizeof(dir), "%s/sys/class/power_supply", sysroot);
	if ((d = opendir(dir)) == NULL) {
		/* no /sys (the BSDs): ACPI (FreeBSD) or apm says whether there is one */
		PowerSupply *ps = *sysroot ? NULL : power_supply_create(POWER_SUPPLY_DIR);

		found = ps && ps->nbatteries > 0;
		if (ps)
			power_supply_destroy(ps);
		return found;
	}
	while (!found && (e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/type", e->d_name);
		if (!readLine(path, value, sizeof(value)) || strcmp(value, "Battery") != 0)
			continue;
		/* a mouse's or a headset's battery is the device's, not the computer's */
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/scope", e->d_name);
		found = !readLine(path, value, sizeof(value)) || strcmp(value, "Device") != 0;
	}
	closedir(d);
	return found;
}

/*
 * A lid that tells when it closes: an input device with the lid switch
 * (SW_LID, the first bit of its switches in /sys). Without /sys (the
 * BSDs) none is known.
 */
Bool WMIsWritableDisk(const char *path)
{
	struct statvfs fs;

	if (path == NULL)
		path = getenv("HOME");
	return path && statvfs(path, &fs) == 0 && !(fs.f_flag & ST_RDONLY) && fs.f_blocks > 0;
}

Bool WMHasWritableDisk(void)
{
	return WMIsWritableDisk("/") || WMIsWritableDisk(NULL);
}

Bool WMHasLid(void)
{
	char dir[1024], path[1200], value[256];
	DIR *d;
	struct dirent *e;
	Bool found = False;

	snprintf(dir, sizeof(dir), "%s/sys/class/input", sysroot);
	if ((d = opendir(dir)) == NULL)
		return False;
	while (!found && (e = readdir(d)) != NULL) {
		const char *last;

		if (strncmp(e->d_name, "input", 5) != 0)
			continue;
		snprintf(path, sizeof(path), "/sys/class/input/%s/capabilities/sw", e->d_name);
		if (!readLine(path, value, sizeof(value)))
			continue;
		/* words of bits, the lowest last */
		last = strrchr(value, ' ');
		found = (strtoul(last ? last + 1 : value, NULL, 16) & 1) != 0;
	}
	closedir(d);
	return found;
}

Bool WMHasBluetooth(void)
{
	char dir[1024];
	DIR *d;
	struct dirent *e;
	Bool found = False;

	if (!hasProgram("bluetoothctl"))
		return False;
	snprintf(dir, sizeof(dir), "%s/sys/class/bluetooth", sysroot);
	if ((d = opendir(dir)) == NULL) {
		/* no /sys: BlueZ itself says whether it has an adapter */
		const char *args[] = { "list", NULL };
		char *out = *sysroot ? NULL : cmd_run("bluetoothctl", args, 0, NULL);

		found = out && strstr(out, "Controller ") != NULL;
		free(out);
		return found;
	}
	while (!found && (e = readdir(d)) != NULL)
		found = strncmp(e->d_name, "hci", 3) == 0 && strchr(e->d_name, ':') == NULL;	/* not hci0:256, a link */
	closedir(d);
	return found;
}

Bool WMHasSoundServerClient(void)
{
	return hasProgram("pactl");
}

Bool WMHasSoundSettings(void)
{
#ifdef __FreeBSD__
	if (!*sysroot && access("/dev/sndstat", R_OK) == 0)
		return True;	/* OSS: the mixers themselves */
#endif
	return WMHasSoundServerClient();
}

Bool WMHasNetworkManagerClient(void)
{
	return hasProgram("nmcli");
}

Bool WMHasNetworkSettings(void)
{
	char iface[32];

	return hasProgram("nmcli") || (!*sysroot && netconf_wpa_iface(iface, sizeof(iface)));
}

Bool WMHasPowerProfiles(void)
{
	return WMReadPowerProfiles(NULL, NULL);
}

WMDockAppState WMDockAppCheck(const WMDockAppInfo *app, const char **why)
{
	const char *missing = NULL;

	if (why)
		*why = NULL;
	if (app == NULL)
		return WMDockAppCannotRun;
	if (app->command ? !WMProgramInstalled(app->command) : !hasProgram(app->program)) {
		if (why)
			*why = N_("Not installed");
		return WMDockAppNotInstalled;
	}
	switch (app->need) {
	case WMNeedProc:
#ifdef __FreeBSD__
		if (!*sysroot)
			break;	/* the dockapps read sysctl there (sysmon.c), no /proc */
#endif
		if (!exists("/proc/stat") || !exists("/proc/meminfo") || !exists("/proc/net/dev"))
			missing = N_("Needs Linux's /proc (not read on this system yet)");
		break;
	case WMNeedBattery:
		if (!WMHasBattery())
			missing = N_("This computer has no battery");
		break;
	case WMNeedSoundServer:
		if (!WMHasSoundSettings())
			missing = N_("Needs pactl (PulseAudio or PipeWire)");
		break;
	case WMNeedBluetooth:
		if (!hasProgram("bluetoothctl"))
			missing = N_("Needs bluetoothctl (BlueZ)");
		else if (!WMHasBluetooth())
			missing = N_("This computer has no Bluetooth adapter");
		break;
	default:
		break;
	}
	if (missing) {
		if (why)
			*why = missing;
		return WMDockAppCannotRun;
	}
	return WMDockAppAvailable;
}

/* the kernel keeps the first characters of a program's name (15 on Linux, 16 to 23 on the BSDs) */
static Bool sameName(const char *comm, const char *program)
{
	size_t n = strlen(comm);

	return strcmp(comm, program) == 0 || (n >= 15 && strncmp(comm, program, n) == 0);
}

/* without Linux's /proc/PID/comm: POSIX ps, this user's processes */
static pid_t runningByPs(const char *program)
{
	const char *args[] = { "-A", "-o", "uid=", "-o", "pid=", "-o", "comm=", NULL };
	char *out = cmd_run("ps", args, 0, NULL), *line, *save = NULL;
	uid_t me = getuid();
	pid_t found = 0;

	for (line = out ? strtok_r(out, "\n", &save) : NULL; line && found == 0; line = strtok_r(NULL, "\n", &save)) {
		long uid, pid;
		char comm[256], *slash;

		if (sscanf(line, "%ld %ld %255s", &uid, &pid, comm) != 3 || (uid_t)uid != me)
			continue;
		slash = strrchr(comm, '/');
		if (sameName(slash ? slash + 1 : comm, program))
			found = (pid_t)pid;
	}
	free(out);
	return found;
}

pid_t WMProgramRunning(const char *program)
{
	char dir[1024], path[1200], comm[64];
	DIR *d;
	struct dirent *e;
	pid_t found = 0;
	uid_t me = getuid();

	if (program == NULL || *program == 0)
		return 0;
	snprintf(dir, sizeof(dir), "%s/proc/self/comm", sysroot);
	if (*sysroot == 0 && access(dir, R_OK) != 0)
		return runningByPs(program);	/* the BSDs: no /proc, or one without comm */
	snprintf(dir, sizeof(dir), "%s/proc", sysroot);
	if ((d = opendir(dir)) == NULL)
		return 0;
	while (found == 0 && (e = readdir(d)) != NULL) {
		struct stat st;

		if (!isdigit((unsigned char)e->d_name[0]))
			continue;
		snprintf(path, sizeof(path), "%s/proc/%s", sysroot, e->d_name);
		if (stat(path, &st) != 0 || (*sysroot == 0 && st.st_uid != me))
			continue;
		snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
		/* the kernel keeps 15 characters of the name */
		if (readLine(path, comm, sizeof(comm)) && sameName(comm, program))
			found = (pid_t)atol(e->d_name);
	}
	closedir(d);
	return found;
}
