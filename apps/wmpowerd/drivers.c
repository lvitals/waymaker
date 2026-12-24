/*
 * drivers.c -- the computer put in a power profile, the way its system has
 *
 * As power-profiles-daemon does, a CPU driver and a platform driver, the
 * first of each kind that this computer answers to, found by what the
 * system has rather than by its name:
 *
 *   Linux, /sys
 *     intel_pstate, amd_pstate   the energy performance preference of each
 *                                cpufreq policy (EPP), the energy bias of
 *                                each processor (EPB) where there is one
 *     cpufreq                    the governor of each policy, where there is
 *                                no EPP (acpi-cpufreq, intel_pstate passive)
 *     platform_profile           the firmware's profile (ACPI)
 *
 *   The BSDs, sysctl(8)
 *     hwpstate_intel             FreeBSD's EPP of each processor, 0 to 100
 *     perfpolicy                 OpenBSD's hw.perfpolicy (and hw.setperf)
 *     est, powernow, cpu         NetBSD's frequency of the processors
 *     cpufreq                    FreeBSD's frequency of the processors where
 *                                there is no EPP (est, hwpstate_amd, acpi_perf)
 *
 * Where the firmware has no profiles the placeholder stands for it: it
 * offers balanced and power-saver and changes nothing, so the programs
 * still know what the person asked for. Nothing is linked: /sys is read
 * and written as files, sysctl(8) run as a program (WCmdRun.h) by its
 * path: the bus starts the service without a PATH, and sysctl(8) is in
 * /sbin, which the default one leaves out.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "wmpowerd.h"

#include <WINGs/WCmdRun.h>

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CPUFREQ_DIR "/sys/devices/system/cpu/cpufreq"
#define POLICY_PREFIX "policy"
#define CPU_DIR "/sys/devices/system/cpu"
#define CPU_PREFIX "cpu"
#define PLATFORM_PROFILE "/sys/firmware/acpi/platform_profile"
#define PLATFORM_CHOICES "/sys/firmware/acpi/platform_profile_choices"

#define TEXT_SIZE 512	/* a line of /sys or of sysctl(8): the longest is a list of choices */
#define VALUE_SIZE 32

/* the governor under which the EPP may be written (intel_pstate keeps it fixed under "performance") */
#define EPP_GOVERNOR "powersave"

/* the energy bias, as the kernel's x86 energy policy names its levels */
enum {
	EPB_PERFORMANCE = 0,
	EPB_NORMAL = 6,
	EPB_BALANCE_POWER = 8,
	EPB_POWER = 15
};

/* FreeBSD's hwpstate_intel: the EPP in percent of its range, the levels of Linux's EPP names */
enum {
	EPP_PERCENT_PERFORMANCE = 0,
	EPP_PERCENT_BALANCE_PERFORMANCE = 50,
	EPP_PERCENT_BALANCE_POWER = 75,
	EPP_PERCENT_POWER = 100
};

/* OpenBSD's hw.setperf: the processors' speed in percent, the lowest for the power saver */
#define SETPERF_LOWEST 0

#define SYSCTL_PROGRAM "/sbin/sysctl"

static const char *root = "";
static const char *sysctlProgram = SYSCTL_PROGRAM;

void hardware_set_root(const char *dir)
{
	root = dir ? dir : "";
}

void hardware_set_sysctl(const char *program)
{
	sysctlProgram = program ? program : SYSCTL_PROGRAM;
}

int profile_of_name(const char *name)
{
	int p;

	for (p = 0; name && p < WMPowerProfileCount; p++)
		if (strcmp(name, WMPowerProfileName((WMPowerProfile)p)) == 0)
			return p;
	return -1;
}

/* --- text ------------------------------------------------------------------------- */

static void trimEnd(char *s)
{
	size_t n = strlen(s);

	while (n > 0 && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
}

/* word is one of the words of list (separated by spaces) */
static Bool hasWord(const char *list, const char *word)
{
	size_t n = strlen(word);
	const char *p = list;

	while ((p = strstr(p, word)) != NULL) {
		Bool starts = p == list || isspace((unsigned char)p[-1]);
		Bool ends = p[n] == 0 || isspace((unsigned char)p[n]);

		if (starts && ends)
			return True;
		p += n;
	}
	return False;
}

/* the first of wanted (NULL ended) that available lists; NULL: none */
static const char *firstAvailable(const char *available, const char *const *wanted)
{
	for (; *wanted; wanted++)
		if (hasWord(available, *wanted))
			return *wanted;
	return NULL;
}

/* --- /sys -------------------------------------------------------------------------- */

/* first, separator and second joined; False when the path would not fit (never a shorter one used) */
static Bool joinPath(char *out, size_t size, const char *first, const char *separator, const char *second)
{
	int n = snprintf(out, size, "%s%s%s", first, separator, second);

	return n >= 0 && (size_t)n < size;
}

/* the first line of a file of /sys (under the root), without its end */
static Bool readSys(const char *path, char *buf, size_t size)
{
	char full[PATH_MAX];
	FILE *f;
	Bool ok;

	if (!joinPath(full, sizeof(full), root, "", path) || (f = fopen(full, "r")) == NULL)
		return False;
	ok = fgets(buf, (int)size, f) != NULL;
	fclose(f);
	if (ok)
		trimEnd(buf);
	return ok;
}

/* the kernel answers a write when the file is closed: a value it refuses fails there */
static Bool writeSys(const char *path, const char *value)
{
	char full[PATH_MAX];
	FILE *f;
	Bool ok;

	if (!joinPath(full, sizeof(full), root, "", path) || (f = fopen(full, "w")) == NULL)
		return False;
	ok = fputs(value, f) >= 0;
	return fclose(f) == 0 && ok;
}

static Bool existsSys(const char *path)
{
	char buf[TEXT_SIZE];

	return readSys(path, buf, sizeof(buf));
}

/*
 * The entries of a directory of /sys whose names are prefix and a number
 * ("policy0", "cpu3"), each given to fn with its path; how many there were,
 * *ok False when fn failed for one of them.
 */
typedef Bool EntryProc(const char *dir, const void *data);

static int forEachEntry(const char *dir, const char *prefix, EntryProc *fn, const void *data, Bool *ok)
{
	char full[PATH_MAX];
	size_t n = strlen(prefix);
	DIR *d;
	struct dirent *e;
	int count = 0;

	*ok = True;
	if (!joinPath(full, sizeof(full), root, "", dir) || (d = opendir(full)) == NULL)
		return 0;
	while ((e = readdir(d)) != NULL) {
		char path[PATH_MAX];

		if (strncmp(e->d_name, prefix, n) != 0 || !isdigit((unsigned char)e->d_name[n]))
			continue;
		if (!joinPath(path, sizeof(path), dir, "/", e->d_name) || !fn(path, data))
			*ok = False;
		count++;
	}
	closedir(d);
	return count;
}

/* a file of an entry ("/sys/.../policy0" and "scaling_governor") */
static Bool readEntry(const char *entry, const char *file, char *buf, size_t size)
{
	char path[PATH_MAX];

	return joinPath(path, sizeof(path), entry, "/", file) && readSys(path, buf, size);
}

static Bool writeEntry(const char *entry, const char *file, const char *value)
{
	char path[PATH_MAX];

	return joinPath(path, sizeof(path), entry, "/", file) && writeSys(path, value);
}

/* the first policy of cpufreq that has file, its path; False: none */
static Bool firstPolicyWith(const char *file, char *policy, size_t size)
{
	char full[PATH_MAX];
	size_t n = strlen(POLICY_PREFIX);
	DIR *d;
	struct dirent *e;
	Bool found = False;

	if (!joinPath(full, sizeof(full), root, "", CPUFREQ_DIR) || (d = opendir(full)) == NULL)
		return False;
	while (!found && (e = readdir(d)) != NULL) {
		char buf[TEXT_SIZE];

		if (strncmp(e->d_name, POLICY_PREFIX, n) != 0 || !isdigit((unsigned char)e->d_name[n]))
			continue;
		found = joinPath(policy, size, CPUFREQ_DIR, "/", e->d_name) && readEntry(policy, file, buf, sizeof(buf));
	}
	closedir(d);
	return found;
}

/* --- intel_pstate, amd_pstate: the EPP of each policy -------------------------------- */

#define EPP_FILE "energy_performance_preference"
#define EPP_CHOICES_FILE "energy_performance_available_preferences"
#define GOVERNOR_FILE "scaling_governor"
#define GOVERNOR_CHOICES_FILE "scaling_available_governors"
#define SCALING_DRIVER_FILE "scaling_driver"
#define EPB_FILE "power/energy_perf_bias"

static const char *const eppPerformance[] = { "performance", NULL };
static const char *const eppBalanced[] = { "balance_performance", NULL };
static const char *const eppBalancedOnBattery[] = { "balance_power", "balance_performance", NULL };
static const char *const eppSaver[] = { "power", NULL };

static const char *const *eppWanted(WMPowerProfile profile, Bool onBattery)
{
	switch (profile) {
	case WMPowerProfilePerformance:
		return eppPerformance;
	case WMPowerProfileSaver:
		return eppSaver;
	default:
		return onBattery ? eppBalancedOnBattery : eppBalanced;
	}
}

static int epbWanted(WMPowerProfile profile, Bool onBattery)
{
	switch (profile) {
	case WMPowerProfilePerformance:
		return EPB_PERFORMANCE;
	case WMPowerProfileSaver:
		return EPB_POWER;
	default:
		return onBattery ? EPB_BALANCE_POWER : EPB_NORMAL;
	}
}

/* the kernel's names of the drivers with an EPP, as power-profiles-daemon reports them */
static const struct {
	const char *scaling, *reported;
} eppDrivers[] = {
	{ "intel_pstate", "intel_pstate" },
	{ "amd-pstate-epp", "amd_pstate" },
	{ "amd-pstate", "amd_pstate" },
};

static unsigned eppProbe(Driver *driver)
{
	char policy[PATH_MAX], scaling[VALUE_SIZE] = "";
	size_t i;

	if (!firstPolicyWith(EPP_FILE, policy, sizeof(policy)))
		return 0;
	readEntry(policy, SCALING_DRIVER_FILE, scaling, sizeof(scaling));
	snprintf(driver->name, sizeof(driver->name), "%s", *scaling ? scaling : "cpufreq_epp");
	for (i = 0; i < sizeof(eppDrivers) / sizeof(eppDrivers[0]); i++)
		if (strcmp(scaling, eppDrivers[i].scaling) == 0)
			snprintf(driver->name, sizeof(driver->name), "%s", eppDrivers[i].reported);
	return PROFILE_BIT(WMPowerProfilePerformance) | PROFILES_ALWAYS;
}

typedef struct {
	const char *const *wanted;
	int epb;
} EppSetting;

static Bool eppPolicy(const char *policy, const void *data)
{
	const EppSetting *s = data;
	char governors[TEXT_SIZE], governor[VALUE_SIZE], choices[TEXT_SIZE];
	const char *epp = s->wanted[0];

	if (readEntry(policy, GOVERNOR_CHOICES_FILE, governors, sizeof(governors)) && hasWord(governors, EPP_GOVERNOR) &&
	    readEntry(policy, GOVERNOR_FILE, governor, sizeof(governor)) && strcmp(governor, EPP_GOVERNOR) != 0 &&
	    !writeEntry(policy, GOVERNOR_FILE, EPP_GOVERNOR))
		return False;
	if (readEntry(policy, EPP_CHOICES_FILE, choices, sizeof(choices))) {
		epp = firstAvailable(choices, s->wanted);
		if (epp == NULL)
			return False;
	}
	return writeEntry(policy, EPP_FILE, epp);
}

/* the bias of a processor that has one ("cpu0/power/energy_perf_bias"); those without it are left */
static Bool epbCpu(const char *cpu, const void *data)
{
	const EppSetting *s = data;
	char value[VALUE_SIZE];

	if (!readEntry(cpu, EPB_FILE, value, sizeof(value)))
		return True;
	snprintf(value, sizeof(value), "%d", s->epb);
	return writeEntry(cpu, EPB_FILE, value);
}

static Bool eppApply(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	EppSetting s;
	Bool eppOk, epbOk;

	(void)driver;
	s.wanted = eppWanted(profile, onBattery);
	s.epb = epbWanted(profile, onBattery);
	if (forEachEntry(CPUFREQ_DIR, POLICY_PREFIX, eppPolicy, &s, &eppOk) == 0)
		return False;
	forEachEntry(CPU_DIR, CPU_PREFIX, epbCpu, &s, &epbOk);
	return eppOk && epbOk;
}

static const DriverOps eppOps = { eppProbe, eppApply };

/* --- cpufreq: the governor of each policy ---------------------------------------------- */

static const char *const governorPerformance[] = { "performance", NULL };
static const char *const governorBalanced[] = { "schedutil", "ondemand", NULL };
/* conservative follows the load slowly, from low; powersave keeps the lowest speed */
static const char *const governorSaver[] = { "conservative", "powersave", NULL };

static const char *const *governorWanted(WMPowerProfile profile)
{
	switch (profile) {
	case WMPowerProfilePerformance:
		return governorPerformance;
	case WMPowerProfileSaver:
		return governorSaver;
	default:
		return governorBalanced;
	}
}

static unsigned governorProbe(Driver *driver)
{
	char policy[PATH_MAX], choices[TEXT_SIZE];
	unsigned profiles = 0;
	int p;

	if (firstPolicyWith(EPP_FILE, policy, sizeof(policy)) ||
	    !firstPolicyWith(GOVERNOR_CHOICES_FILE, policy, sizeof(policy)) ||
	    !readEntry(policy, GOVERNOR_CHOICES_FILE, choices, sizeof(choices)))
		return 0;
	for (p = 0; p < WMPowerProfileCount; p++)
		if (firstAvailable(choices, governorWanted((WMPowerProfile)p)))
			profiles |= PROFILE_BIT(p);
	snprintf(driver->name, sizeof(driver->name), "cpufreq");
	return profiles;
}

static Bool governorPolicy(const char *policy, const void *data)
{
	const char *const *wanted = data;
	char choices[TEXT_SIZE];
	const char *governor;

	if (!readEntry(policy, GOVERNOR_CHOICES_FILE, choices, sizeof(choices)) ||
	    (governor = firstAvailable(choices, wanted)) == NULL)
		return False;
	return writeEntry(policy, GOVERNOR_FILE, governor);
}

static Bool governorApply(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	Bool ok;

	(void)driver;
	(void)onBattery;
	return forEachEntry(CPUFREQ_DIR, POLICY_PREFIX, governorPolicy, governorWanted(profile), &ok) > 0 && ok;
}

static const DriverOps governorOps = { governorProbe, governorApply };

/* --- platform_profile: the firmware's own -------------------------------------------- */

static const char *const platformPerformance[] = { "performance", NULL };
static const char *const platformBalanced[] = { "balanced", NULL };
static const char *const platformSaver[] = { "low-power", "quiet", "cool", NULL };

static const char *const *platformWanted(WMPowerProfile profile)
{
	switch (profile) {
	case WMPowerProfilePerformance:
		return platformPerformance;
	case WMPowerProfileSaver:
		return platformSaver;
	default:
		return platformBalanced;
	}
}

static unsigned platformProbe(Driver *driver)
{
	char choices[TEXT_SIZE];
	unsigned profiles = 0;
	int p;

	if (!existsSys(PLATFORM_PROFILE) || !readSys(PLATFORM_CHOICES, choices, sizeof(choices)))
		return 0;
	for (p = 0; p < WMPowerProfileCount; p++)
		if (firstAvailable(choices, platformWanted((WMPowerProfile)p)))
			profiles |= PROFILE_BIT(p);
	snprintf(driver->name, sizeof(driver->name), "platform_profile");
	return profiles;
}

static Bool platformApply(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	char choices[TEXT_SIZE];
	const char *value;

	(void)driver;
	(void)onBattery;
	if (!readSys(PLATFORM_CHOICES, choices, sizeof(choices)) ||
	    (value = firstAvailable(choices, platformWanted(profile))) == NULL)
		return False;
	return writeSys(PLATFORM_PROFILE, value);
}

static const DriverOps platformOps = { platformProbe, platformApply };

/* --- sysctl(8) ------------------------------------------------------------------------ */

static Bool sysctlGet(const char *name, char *buf, size_t size)
{
	const char *args[] = { "-n", name, NULL };
	int status = 1;
	char *out = cmd_run(sysctlProgram, args, 0, &status);
	Bool ok = out && status == 0;

	if (ok) {
		snprintf(buf, size, "%s", out);
		trimEnd(buf);
		ok = *buf != 0;
	}
	free(out);
	return ok;
}

static Bool sysctlSet(const char *name, const char *value)
{
	char assignment[TEXT_SIZE];
	const char *args[] = { assignment, NULL };
	int status = 1;

	snprintf(assignment, sizeof(assignment), "%s=%s", name, value);
	free(cmd_run(sysctlProgram, args, 1, &status));
	return status == 0;
}

static Bool sysctlSetInt(const char *name, int value)
{
	char text[VALUE_SIZE];

	snprintf(text, sizeof(text), "%d", value);
	return sysctlSet(name, text);
}

/* --- hwpstate_intel: FreeBSD's EPP of each processor --------------------------------- */

#define HWPSTATE_EPP "dev.hwpstate_intel.%d.epp"

static int hwpstateWanted(WMPowerProfile profile, Bool onBattery)
{
	switch (profile) {
	case WMPowerProfilePerformance:
		return EPP_PERCENT_PERFORMANCE;
	case WMPowerProfileSaver:
		return EPP_PERCENT_POWER;
	default:
		return onBattery ? EPP_PERCENT_BALANCE_POWER : EPP_PERCENT_BALANCE_PERFORMANCE;
	}
}

static void hwpstateNode(char *node, size_t size, int unit)
{
	snprintf(node, size, HWPSTATE_EPP, unit);
}

static unsigned hwpstateProbe(Driver *driver)
{
	char node[DRIVER_NODE_SIZE], value[VALUE_SIZE];

	hwpstateNode(node, sizeof(node), 0);
	if (!sysctlGet(node, value, sizeof(value)))
		return 0;
	snprintf(driver->name, sizeof(driver->name), "hwpstate_intel");
	return PROFILE_BIT(WMPowerProfilePerformance) | PROFILES_ALWAYS;
}

/* every processor, up to the first that has no such node */
static Bool hwpstateApply(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	char node[DRIVER_NODE_SIZE], value[VALUE_SIZE];
	int unit;
	Bool ok = True;

	(void)driver;
	for (unit = 0;; unit++) {
		hwpstateNode(node, sizeof(node), unit);
		if (!sysctlGet(node, value, sizeof(value)))
			break;
		if (!sysctlSetInt(node, hwpstateWanted(profile, onBattery)))
			ok = False;
	}
	return unit > 0 && ok;
}

static const DriverOps hwpstateOps = { hwpstateProbe, hwpstateApply };

/* --- perfpolicy: OpenBSD's ------------------------------------------------------------- */

#define PERFPOLICY "hw.perfpolicy"
#define SETPERF "hw.setperf"
#define PERFPOLICY_HIGH "high"
#define PERFPOLICY_AUTO "auto"	/* the speed follows the load, lower on battery */
#define PERFPOLICY_MANUAL "manual"	/* the speed hw.setperf says */

static unsigned perfpolicyProbe(Driver *driver)
{
	char value[VALUE_SIZE];

	if (!sysctlGet(PERFPOLICY, value, sizeof(value)))
		return 0;
	snprintf(driver->name, sizeof(driver->name), "perfpolicy");
	return PROFILE_BIT(WMPowerProfilePerformance) | PROFILES_ALWAYS;
}

static Bool perfpolicyApply(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	(void)driver;
	(void)onBattery;
	switch (profile) {
	case WMPowerProfilePerformance:
		return sysctlSet(PERFPOLICY, PERFPOLICY_HIGH);
	case WMPowerProfileSaver:
		return sysctlSet(PERFPOLICY, PERFPOLICY_MANUAL) && sysctlSetInt(SETPERF, SETPERF_LOWEST);
	default:
		return sysctlSet(PERFPOLICY, PERFPOLICY_AUTO);
	}
}

static const DriverOps perfpolicyOps = { perfpolicyProbe, perfpolicyApply };

/* --- the frequency of the processors: NetBSD's, FreeBSD's cpufreq(4) ------------------ */

/*
 * The nodes of the processors' frequency, by the driver that gives them:
 * the frequencies it takes (MHz, by spaces; FreeBSD's each followed by
 * "/" and its power) and the one asked. NetBSD's Enhanced SpeedStep,
 * PowerNow!, its generic one; FreeBSD's cpufreq(4), whose first processor
 * sets them all, over whichever driver it has (est, hwpstate_amd,
 * acpi_perf). Without a governor there is no balanced speed: balanced is
 * the highest (as the computer starts), the power saver the lowest. Where
 * the highest is the turbo one (listed 1 MHz over the nominal speed, as
 * ACPI gives it), performance is offered: the turbo one, balanced the
 * nominal speed.
 */
static const struct {
	const char *name, *available, *target;
} frequencySources[] = {
	{ "est", "machdep.est.frequency.available", "machdep.est.frequency.target" },
	{ "powernow", "machdep.powernow.frequency.available", "machdep.powernow.frequency.target" },
	{ "cpu", "machdep.cpu.frequency.available", "machdep.cpu.frequency.target" },
	{ "cpufreq", "dev.cpu.0.freq_levels", "dev.cpu.0.freq" },
};

#define FREQUENCY_SOURCES (sizeof(frequencySources) / sizeof(frequencySources[0]))
#define TURBO_STEP 1	/* MHz: the turbo level over the nominal one */

typedef struct {
	long lowest, highest;
	long nominal;	/* the highest without the turbo one; the highest when there is none */
} FrequencyRange;

/* the lowest and the highest of the frequencies a node lists; False: none */
static Bool frequencyRange(const char *available, FrequencyRange *r)
{
	char list[TEXT_SIZE];
	const char *p;
	Bool any = False;
	long second = -1;

	if (!sysctlGet(available, list, sizeof(list)))
		return False;
	for (p = list; *p;) {
		char *end;
		long f = strtol(p, &end, 10);

		if (end == p)
			break;
		if (!any || f < r->lowest)
			r->lowest = f;
		if (!any || f > r->highest) {
			if (any)
				second = r->highest;
			r->highest = f;
		} else if (f < r->highest && f > second) {
			second = f;
		}
		any = True;
		p = end + strcspn(end, " \t");	/* past the level's power, if it has one */
	}
	if (any)
		r->nominal = second >= 0 && r->highest - second == TURBO_STEP ? second : r->highest;
	return any;
}

static unsigned frequencyProbe(Driver *driver)
{
	size_t i;
	FrequencyRange r;

	for (i = 0; i < FREQUENCY_SOURCES; i++) {
		if (!frequencyRange(frequencySources[i].available, &r))
			continue;
		snprintf(driver->name, sizeof(driver->name), "%s", frequencySources[i].name);
		snprintf(driver->node, sizeof(driver->node), "%s", frequencySources[i].target);
		return PROFILES_ALWAYS | (r.nominal != r.highest ? PROFILE_BIT(WMPowerProfilePerformance) : 0);
	}
	return 0;
}

static Bool frequencyApply(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	char value[VALUE_SIZE];
	FrequencyRange r;
	size_t i;
	long f;

	(void)onBattery;
	for (i = 0; i < FREQUENCY_SOURCES; i++)
		if (strcmp(driver->node, frequencySources[i].target) == 0)
			break;
	if (i == FREQUENCY_SOURCES || !frequencyRange(frequencySources[i].available, &r))
		return False;
	switch (profile) {
	case WMPowerProfilePerformance:
		f = r.highest;
		break;
	case WMPowerProfileSaver:
		f = r.lowest;
		break;
	default:
		f = r.nominal;
		break;
	}
	snprintf(value, sizeof(value), "%ld", f);
	return sysctlSet(driver->node, value);
}

static const DriverOps frequencyOps = { frequencyProbe, frequencyApply };

/* --- placeholder ---------------------------------------------------------------------- */

static unsigned placeholderProbe(Driver *driver)
{
	snprintf(driver->name, sizeof(driver->name), "placeholder");
	return PROFILES_ALWAYS;
}

static Bool placeholderApply(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	(void)driver;
	(void)profile;
	(void)onBattery;
	return True;
}

static const DriverOps placeholderOps = { placeholderProbe, placeholderApply };

/* --- the drivers of this computer ------------------------------------------------------ */

/* in the order they are tried: the most precise first */
static const DriverOps *const cpuDrivers[] = { &eppOps, &governorOps, &hwpstateOps, &perfpolicyOps, &frequencyOps };
static const DriverOps *const platformDrivers[] = { &platformOps, &placeholderOps };

static void probeKind(Driver *driver, const DriverOps *const *ops, size_t count)
{
	size_t i;

	memset(driver, 0, sizeof(*driver));
	for (i = 0; i < count && driver->profiles == 0; i++) {
		Driver tried;

		memset(&tried, 0, sizeof(tried));
		tried.ops = ops[i];
		tried.profiles = ops[i]->probe(&tried);
		if (tried.profiles != 0)
			*driver = tried;
	}
}

void hardware_probe(Hardware *hw)
{
	probeKind(&hw->cpu, cpuDrivers, sizeof(cpuDrivers) / sizeof(cpuDrivers[0]));
	probeKind(&hw->platform, platformDrivers, sizeof(platformDrivers) / sizeof(platformDrivers[0]));
}

unsigned hardware_offered(const Hardware *hw)
{
	return hw->cpu.profiles | hw->platform.profiles | PROFILES_ALWAYS;
}

static Bool applyDriver(const Driver *driver, WMPowerProfile profile, Bool onBattery)
{
	if (driver->ops == NULL || !(driver->profiles & PROFILE_BIT(profile)))
		return True;
	return driver->ops->apply(driver, profile, onBattery);
}

Bool hardware_apply(const Hardware *hw, WMPowerProfile profile, Bool onBattery)
{
	Bool cpu = applyDriver(&hw->cpu, profile, onBattery);
	Bool platform = applyDriver(&hw->platform, profile, onBattery);

	return cpu && platform;
}
