/*
 * wmpowerd.h -- the power profiles of the computer, what sets them and who holds them
 *
 * Drivers (drivers.c) put the computer in a profile, each the way its
 * system has: a CPU driver for the processors, a platform driver for the
 * firmware's own profile (the fans, the power limits). They are found by
 * what the system has, not by its name: Linux's /sys, else the sysctl(8)
 * of the BSDs. The choice (choice.c) is the profile the person chose and
 * the holds programs put on it (a game asks for performance, a long job
 * for the power saver); the profile in use comes from both.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMPOWERD_H
#define WMPOWERD_H

#include <WINGs/WINGs.h>

/* a profile in a set of them */
#define PROFILE_BIT(profile) (1u << (unsigned)(profile))
/* every system can offer these: the placeholder gives them where no driver does */
#define PROFILES_ALWAYS (PROFILE_BIT(WMPowerProfileBalanced) | PROFILE_BIT(WMPowerProfileSaver))

#define DRIVER_NAME_SIZE 32
#define DRIVER_NODE_SIZE 64

typedef struct Driver Driver;

typedef struct {
	/* the profiles it gives on this computer (PROFILE_BIT), its name written; 0: not here */
	unsigned (*probe)(Driver *driver);
	/* the computer put in that profile; onBattery: the balanced one leans to saving */
	Bool (*apply)(const Driver *driver, WMPowerProfile profile, Bool onBattery);
} DriverOps;

struct Driver {
	char name[DRIVER_NAME_SIZE];	/* as power-profiles-daemon names its own: "intel_pstate", "platform_profile"... */
	char node[DRIVER_NODE_SIZE];	/* the sysctl node it found ("machdep.est.frequency"), "" for /sys */
	unsigned profiles;	/* PROFILE_BIT of those it gives; 0: none found */
	const DriverOps *ops;
};

typedef struct {
	Driver cpu;
	Driver platform;	/* the placeholder when the firmware has no profiles */
} Hardware;

/* the drivers of this computer, the first that answers of each kind */
void hardware_probe(Hardware *hw);
/* the profiles offered: those of either driver, balanced and power-saver always */
unsigned hardware_offered(const Hardware *hw);
/* each driver that gives the profile puts the computer in it; False when one failed */
Bool hardware_apply(const Hardware *hw, WMPowerProfile profile, Bool onBattery);
/* tests: a directory standing for /, and the sysctl(8) asked (NULL: the system's) */
void hardware_set_root(const char *root);
void hardware_set_sysctl(const char *program);

/* the profile of a name ("balanced"...); -1: none */
int profile_of_name(const char *name);

/* --- the choice: the person's profile and the holds of programs ------------------- */

typedef struct {
	unsigned cookie;	/* what HoldProfile answered, for ReleaseProfile */
	WMPowerProfile profile;	/* performance or power-saver */
	char *reason, *applicationId;
	char *owner;	/* the connection that asked: the hold goes when it leaves the bus */
} Hold;

typedef struct {
	WMPowerProfile chosen;	/* the person's (ActiveProfile set) */
	Bool batteryAware;	/* the balanced profile saves more on battery */
	Hold *holds;
	int count, capacity;
	unsigned lastCookie;
} Choice;

void choice_init(Choice *c, WMPowerProfile chosen);
void choice_free(Choice *c);
/* the profile in use: a power-saver hold first, then a performance one, else the chosen */
WMPowerProfile choice_active(const Choice *c);
/* a hold of performance or power-saver; its cookie, 0 for another profile */
unsigned choice_hold(Choice *c, WMPowerProfile profile, const char *reason, const char *applicationId,
		     const char *owner);
/* the hold of that cookie let go; False: none (or not that owner's, owner NULL: anyone's) */
Bool choice_release(Choice *c, unsigned cookie, const char *owner);
/* the cookie of a hold of owner, 0 when it has none left; for releasing them one by one */
unsigned choice_hold_of(const Choice *c, const char *owner);

#endif
