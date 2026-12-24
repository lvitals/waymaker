/*
 * test_wmpowerd.c -- the drivers on a /sys and a sysctl(8) of the tests' own,
 * and the holds of the programs on the person's profile
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../wmpowerd.h"
#include "test.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT "tests/root.tmp"
#define SYSCTL_DIR "tests/sysctl.tmp"
#define FAKE_SYSCTL "tests/fakesysctl"
#define PATH_SIZE 1024
#define VALUE_SIZE 256
#define DIR_MODE 0700

#define CPUFREQ ROOT "/sys/devices/system/cpu/cpufreq"
#define CPUS ROOT "/sys/devices/system/cpu"
#define ACPI ROOT "/sys/firmware/acpi"

#define ALL_PROFILES (PROFILE_BIT(WMPowerProfilePerformance) | PROFILES_ALWAYS)

/* --- a tree of files ------------------------------------------------------------------ */

static void makeDirs(const char *path)
{
	char partial[PATH_SIZE];
	size_t i;

	for (i = 0; path[i]; i++) {
		if (path[i] != '/' || i == 0)
			continue;
		memcpy(partial, path, i);
		partial[i] = 0;
		mkdir(partial, DIR_MODE);
	}
	mkdir(path, DIR_MODE);
}

/* a file with that line, its directories made */
static void put(const char *path, const char *value)
{
	char dir[PATH_SIZE];
	char *slash;
	FILE *f;

	snprintf(dir, sizeof(dir), "%s", path);
	if ((slash = strrchr(dir, '/')) != NULL) {
		*slash = 0;
		makeDirs(dir);
	}
	if ((f = fopen(path, "w")) != NULL) {
		fprintf(f, "%s\n", value);
		fclose(f);
	}
}

/* its first line, without its end; "" when there is none */
static const char *get(const char *path)
{
	static char value[VALUE_SIZE];
	FILE *f = fopen(path, "r");

	value[0] = 0;
	if (f) {
		if (fgets(value, sizeof(value), f) == NULL)
			value[0] = 0;
		fclose(f);
	}
	value[strcspn(value, "\n")] = 0;
	return value;
}

static void removeTree(const char *path)
{
	char command[PATH_SIZE];

	snprintf(command, sizeof(command), "rm -rf %s", path);
	if (system(command) != 0)
		fprintf(stderr, "could not remove %s\n", path);
}

/* an empty /sys and an empty sysctl for each test */
static void fresh(void)
{
	removeTree(ROOT);
	removeTree(SYSCTL_DIR);
	makeDirs(ROOT);
	makeDirs(SYSCTL_DIR);
	hardware_set_root(ROOT);
	hardware_set_sysctl(FAKE_SYSCTL);
	setenv("FAKE_SYSCTL_DIR", SYSCTL_DIR, 1);
}

static void sysctlPut(const char *name, const char *value)
{
	char path[PATH_SIZE];

	snprintf(path, sizeof(path), "%s/%s", SYSCTL_DIR, name);
	put(path, value);
}

static const char *sysctlGet(const char *name)
{
	char path[PATH_SIZE];

	snprintf(path, sizeof(path), "%s/%s", SYSCTL_DIR, name);
	return get(path);
}

/* --- the drivers ----------------------------------------------------------------------- */

static void testNames(void)
{
	CHECK_INT(profile_of_name("performance"), WMPowerProfilePerformance);
	CHECK_INT(profile_of_name("balanced"), WMPowerProfileBalanced);
	CHECK_INT(profile_of_name("power-saver"), WMPowerProfileSaver);
	CHECK_INT(profile_of_name("turbo"), -1);
	CHECK_INT(profile_of_name(NULL), -1);
}

/* nothing to drive: the placeholder alone, balanced and power-saver offered */
static void testNothing(void)
{
	Hardware hw;

	fresh();
	hardware_probe(&hw);
	CHECK_INT((int)hw.cpu.profiles, 0);
	CHECK_STR(hw.platform.name, "placeholder");
	CHECK_INT((int)hardware_offered(&hw), (int)PROFILES_ALWAYS);
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, True));
}

static void eppPolicy(const char *policy, const char *governor)
{
	char path[PATH_SIZE];

	snprintf(path, sizeof(path), CPUFREQ "/%s/energy_performance_preference", policy);
	put(path, "balance_performance");
	snprintf(path, sizeof(path), CPUFREQ "/%s/energy_performance_available_preferences", policy);
	put(path, "default performance balance_performance balance_power power");
	snprintf(path, sizeof(path), CPUFREQ "/%s/scaling_governor", policy);
	put(path, governor);
	snprintf(path, sizeof(path), CPUFREQ "/%s/scaling_available_governors", policy);
	put(path, "performance powersave");
	snprintf(path, sizeof(path), CPUFREQ "/%s/scaling_driver", policy);
	put(path, "intel_pstate");
}

/* intel_pstate: the EPP of each policy, the governor that lets it be written, the EPB */
static void testEpp(void)
{
	Hardware hw;

	fresh();
	eppPolicy("policy0", "performance");
	eppPolicy("policy1", "powersave");
	put(CPUS "/cpu0/power/energy_perf_bias", "6");
	makeDirs(CPUS "/cpu1");	/* a processor without EPB is left as it is */
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "intel_pstate");
	CHECK_INT((int)hw.cpu.profiles, (int)ALL_PROFILES);
	CHECK_STR(hw.platform.name, "placeholder");
	CHECK_INT((int)hardware_offered(&hw), (int)ALL_PROFILES);

	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(get(CPUFREQ "/policy0/energy_performance_preference"), "power");
	CHECK_STR(get(CPUFREQ "/policy1/energy_performance_preference"), "power");
	CHECK_STR(get(CPUFREQ "/policy0/scaling_governor"), "powersave");
	CHECK_STR(get(CPUS "/cpu0/power/energy_perf_bias"), "15");

	CHECK(hardware_apply(&hw, WMPowerProfilePerformance, False));
	CHECK_STR(get(CPUFREQ "/policy1/energy_performance_preference"), "performance");
	CHECK_STR(get(CPUS "/cpu0/power/energy_perf_bias"), "0");

	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(get(CPUFREQ "/policy0/energy_performance_preference"), "balance_performance");
	CHECK_STR(get(CPUS "/cpu0/power/energy_perf_bias"), "6");

	/* on battery the balanced profile leans to saving */
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, True));
	CHECK_STR(get(CPUFREQ "/policy0/energy_performance_preference"), "balance_power");
	CHECK_STR(get(CPUS "/cpu0/power/energy_perf_bias"), "8");

	/* amd_pstate reported as power-profiles-daemon names it */
	put(CPUFREQ "/policy0/scaling_driver", "amd-pstate-epp");
	put(CPUFREQ "/policy1/scaling_driver", "amd-pstate-epp");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "amd_pstate");
}

static void governorPolicy(const char *policy, const char *available)
{
	char path[PATH_SIZE];

	snprintf(path, sizeof(path), CPUFREQ "/%s/scaling_governor", policy);
	put(path, "schedutil");
	snprintf(path, sizeof(path), CPUFREQ "/%s/scaling_available_governors", policy);
	put(path, available);
	snprintf(path, sizeof(path), CPUFREQ "/%s/scaling_driver", policy);
	put(path, "intel_cpufreq");
}

/* no EPP (intel_pstate passive, acpi-cpufreq): the governors */
static void testGovernor(void)
{
	Hardware hw;

	fresh();
	governorPolicy("policy0", "conservative ondemand userspace powersave performance schedutil");
	governorPolicy("policy1", "conservative ondemand userspace powersave performance schedutil");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "cpufreq");
	CHECK_INT((int)hw.cpu.profiles, (int)ALL_PROFILES);

	CHECK(hardware_apply(&hw, WMPowerProfilePerformance, False));
	CHECK_STR(get(CPUFREQ "/policy0/scaling_governor"), "performance");
	CHECK_STR(get(CPUFREQ "/policy1/scaling_governor"), "performance");
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(get(CPUFREQ "/policy1/scaling_governor"), "conservative");
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, True));
	CHECK_STR(get(CPUFREQ "/policy0/scaling_governor"), "schedutil");

	/* only what the policies have: no performance governor, no performance profile */
	fresh();
	governorPolicy("policy0", "ondemand powersave");
	hardware_probe(&hw);
	CHECK_INT((int)hw.cpu.profiles, (int)PROFILES_ALWAYS);
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(get(CPUFREQ "/policy0/scaling_governor"), "powersave");
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(get(CPUFREQ "/policy0/scaling_governor"), "ondemand");
}

/* the firmware's profile beside the processors' */
static void testPlatform(void)
{
	Hardware hw;

	fresh();
	put(ACPI "/platform_profile", "balanced");
	put(ACPI "/platform_profile_choices", "quiet balanced performance");
	governorPolicy("policy0", "powersave performance schedutil");
	hardware_probe(&hw);
	CHECK_STR(hw.platform.name, "platform_profile");
	CHECK_INT((int)hw.platform.profiles, (int)ALL_PROFILES);
	CHECK_STR(hw.cpu.name, "cpufreq");

	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(get(ACPI "/platform_profile"), "quiet");	/* no low-power: the next one wanted */
	CHECK_STR(get(CPUFREQ "/policy0/scaling_governor"), "powersave");
	CHECK(hardware_apply(&hw, WMPowerProfilePerformance, False));
	CHECK_STR(get(ACPI "/platform_profile"), "performance");

	/* a firmware without balanced: still offered (always), the firmware left there */
	put(ACPI "/platform_profile_choices", "low-power performance");
	hardware_probe(&hw);
	CHECK_INT((int)hw.platform.profiles,
		  (int)(PROFILE_BIT(WMPowerProfileSaver) | PROFILE_BIT(WMPowerProfilePerformance)));
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(get(ACPI "/platform_profile"), "performance");
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(get(ACPI "/platform_profile"), "low-power");
}

/* FreeBSD: hwpstate_intel's EPP of each processor */
static void testHwpstate(void)
{
	Hardware hw;

	fresh();
	sysctlPut("dev.hwpstate_intel.0.epp", "50");
	sysctlPut("dev.hwpstate_intel.1.epp", "50");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "hwpstate_intel");
	CHECK_INT((int)hw.cpu.profiles, (int)ALL_PROFILES);
	CHECK(hardware_apply(&hw, WMPowerProfilePerformance, False));
	CHECK_STR(sysctlGet("dev.hwpstate_intel.0.epp"), "0");
	CHECK_STR(sysctlGet("dev.hwpstate_intel.1.epp"), "0");
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(sysctlGet("dev.hwpstate_intel.1.epp"), "100");
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, True));
	CHECK_STR(sysctlGet("dev.hwpstate_intel.0.epp"), "75");
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(sysctlGet("dev.hwpstate_intel.0.epp"), "50");
}

/* OpenBSD: hw.perfpolicy, the power saver at the lowest hw.setperf */
static void testPerfpolicy(void)
{
	Hardware hw;

	fresh();
	sysctlPut("hw.perfpolicy", "auto");
	sysctlPut("hw.setperf", "100");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "perfpolicy");
	CHECK(hardware_apply(&hw, WMPowerProfilePerformance, False));
	CHECK_STR(sysctlGet("hw.perfpolicy"), "high");
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(sysctlGet("hw.perfpolicy"), "manual");
	CHECK_STR(sysctlGet("hw.setperf"), "0");
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(sysctlGet("hw.perfpolicy"), "auto");
}

/* NetBSD: the frequency of the processors, balanced the highest, the power saver the lowest */
static void testFrequency(void)
{
	Hardware hw;

	fresh();
	sysctlPut("machdep.est.frequency.available", "2400 1600 800");
	sysctlPut("machdep.est.frequency.target", "2400");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "est");
	CHECK_STR(hw.cpu.node, "machdep.est.frequency.target");
	CHECK_INT((int)hw.cpu.profiles, (int)PROFILES_ALWAYS);
	CHECK_INT((int)hardware_offered(&hw), (int)PROFILES_ALWAYS);
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(sysctlGet("machdep.est.frequency.target"), "800");
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(sysctlGet("machdep.est.frequency.target"), "2400");
}

/* FreeBSD's cpufreq(4) without an EPP: its levels each with their power, the first processor's; the turbo one for performance */
static void testCpufreq(void)
{
	Hardware hw;

	fresh();
	sysctlPut("dev.cpu.0.freq_levels", "2401/35000 2400/35000 1600/18000 800/9000");
	sysctlPut("dev.cpu.0.freq", "2401");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "cpufreq");
	CHECK_STR(hw.cpu.node, "dev.cpu.0.freq");
	CHECK_INT((int)hw.cpu.profiles, (int)(PROFILES_ALWAYS | PROFILE_BIT(WMPowerProfilePerformance)));
	CHECK(hardware_apply(&hw, WMPowerProfileSaver, False));
	CHECK_STR(sysctlGet("dev.cpu.0.freq"), "800");
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(sysctlGet("dev.cpu.0.freq"), "2400");
	CHECK(hardware_apply(&hw, WMPowerProfilePerformance, False));
	CHECK_STR(sysctlGet("dev.cpu.0.freq"), "2401");

	/* without a turbo level, in any order: no performance, balanced the highest */
	fresh();
	sysctlPut("dev.cpu.0.freq_levels", "800/9000 2400/35000 1600/18000");
	sysctlPut("dev.cpu.0.freq", "800");
	hardware_probe(&hw);
	CHECK_INT((int)hw.cpu.profiles, (int)PROFILES_ALWAYS);
	CHECK(hardware_apply(&hw, WMPowerProfileBalanced, False));
	CHECK_STR(sysctlGet("dev.cpu.0.freq"), "2400");
}

/* hwpstate_intel before cpufreq(4), which lists the processors' levels beside it */
static void testHwpstateFirst(void)
{
	Hardware hw;

	fresh();
	sysctlPut("dev.hwpstate_intel.0.epp", "50");
	sysctlPut("dev.cpu.0.freq_levels", "2400/-1");
	sysctlPut("dev.cpu.0.freq", "2400");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "hwpstate_intel");
}

/* /sys first: a Linux with a sysctl(8) answering does not take the BSDs' drivers */
static void testOrder(void)
{
	Hardware hw;

	fresh();
	governorPolicy("policy0", "powersave performance schedutil");
	sysctlPut("hw.perfpolicy", "auto");
	hardware_probe(&hw);
	CHECK_STR(hw.cpu.name, "cpufreq");
	CHECK(hardware_apply(&hw, WMPowerProfilePerformance, False));
	CHECK_STR(sysctlGet("hw.perfpolicy"), "auto");
}

/* a value the kernel refuses (a governor gone): the apply says so */
static void testRefused(void)
{
	Hardware hw;

	fresh();
	governorPolicy("policy0", "powersave performance schedutil");
	hardware_probe(&hw);
	put(CPUFREQ "/policy0/scaling_available_governors", "userspace");
	CHECK(!hardware_apply(&hw, WMPowerProfilePerformance, False));
}

/* --- the choice -------------------------------------------------------------------------- */

static void testChoice(void)
{
	Choice c;
	unsigned perf, saver, other;

	choice_init(&c, WMPowerProfileBalanced);
	CHECK_INT(choice_active(&c), WMPowerProfileBalanced);
	CHECK(c.batteryAware);

	/* balanced cannot be held */
	CHECK_INT((int)choice_hold(&c, WMPowerProfileBalanced, "r", "app", ":1.1"), 0);

	perf = choice_hold(&c, WMPowerProfilePerformance, "a game", "org.example.Game", ":1.1");
	CHECK(perf != 0);
	CHECK_INT(choice_active(&c), WMPowerProfilePerformance);

	/* the power saver wins over performance */
	saver = choice_hold(&c, WMPowerProfileSaver, "a long job", "org.example.Job", ":1.2");
	CHECK(saver != 0 && saver != perf);
	CHECK_INT(choice_active(&c), WMPowerProfileSaver);
	CHECK_INT(c.count, 2);
	CHECK_STR(c.holds[1].reason, "a long job");

	/* only its owner lets a hold go */
	CHECK(!choice_release(&c, saver, ":1.1"));
	CHECK(choice_release(&c, saver, ":1.2"));
	CHECK(!choice_release(&c, saver, ":1.2"));
	CHECK_INT(choice_active(&c), WMPowerProfilePerformance);

	/* the holds of a connection, one by one */
	other = choice_hold(&c, WMPowerProfilePerformance, "", "", ":1.1");
	CHECK(other != perf);
	CHECK(choice_hold_of(&c, ":1.1") != 0);
	CHECK_INT((int)choice_hold_of(&c, ":1.9"), 0);
	CHECK(choice_release(&c, choice_hold_of(&c, ":1.1"), NULL));
	CHECK(choice_release(&c, choice_hold_of(&c, ":1.1"), NULL));
	CHECK_INT((int)choice_hold_of(&c, ":1.1"), 0);
	CHECK_INT(choice_active(&c), WMPowerProfileBalanced);

	/* the chosen one when nothing is held */
	c.chosen = WMPowerProfileSaver;
	CHECK_INT(choice_active(&c), WMPowerProfileSaver);
	choice_free(&c);
	CHECK_INT(c.count, 0);
}

/* the cookies never 0, never one still held when the counter wraps */
static void testCookies(void)
{
	Choice c;
	unsigned first, next;

	choice_init(&c, WMPowerProfileBalanced);
	c.lastCookie = (unsigned)-1 - 1;
	first = choice_hold(&c, WMPowerProfileSaver, "", "", ":1.1");
	CHECK(first == (unsigned)-1);
	next = choice_hold(&c, WMPowerProfileSaver, "", "", ":1.1");
	CHECK_INT((int)next, 1);
	c.lastCookie = (unsigned)-1 - 1;
	next = choice_hold(&c, WMPowerProfileSaver, "", "", ":1.1");
	CHECK(next != first && next != 0 && next != 1);
	choice_free(&c);
}

int main(void)
{
	RUN(testNames);
	RUN(testNothing);
	RUN(testEpp);
	RUN(testGovernor);
	RUN(testPlatform);
	RUN(testHwpstate);
	RUN(testPerfpolicy);
	RUN(testFrequency);
	RUN(testCpufreq);
	RUN(testHwpstateFirst);
	RUN(testOrder);
	RUN(testRefused);
	RUN(testChoice);
	RUN(testCookies);
	removeTree(ROOT);
	removeTree(SYSCTL_DIR);
	return testsDone();
}
