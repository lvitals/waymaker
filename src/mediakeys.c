/*
 * mediakeys.c -- the media keys of the keyboard
 *
 *   XF86AudioRaiseVolume, XF86AudioLowerVolume: the volume of the default
 *     output 5% up or down (never over 100%, 150% with AllowVolumeAbove100),
 *     unmuting it;
 *   XF86AudioMute: the default output muted or not;
 *   XF86AudioMicMute: the default input muted or not;
 *   XF86MonBrightnessUp, XF86MonBrightnessDown: the screen 5% brighter or
 *     darker (never black);
 *   XF86KbdBrightnessUp, XF86KbdBrightnessDown, XF86KbdLightOnOff: the light
 *     of the keyboard.
 *
 * Held, they repeat at the keyboard's rate. Each change shows the on-screen
 * display (osd.c).
 *
 * FreeBSD: a ThinkPad's Fn+Home and Fn+End reach no keyboard there; acpi_ibm
 * tells devd(8) (notify 0x10 and 0x11, with dev.acpi_ibm.0.events=1), and
 * they are read from its socket as the brightness keys.
 *
 * The sound is the system's as the dockapp wayaudio reads it (WAudio.h):
 * pactl (PulseAudio or PipeWire), else OSS on the BSDs; nothing is linked.
 * The screen is the backlight the firmware gives (else the platform's, else
 * the GPU's), the keyboard the LED whose function is kbd_backlight; written
 * in /sys when the user may, else through systemd-logind (busctl ...
 * SetBrightness), which lets the user of the session do it.
 *
 * At the session's start, the output and input the user chose last are
 * put back where the system forgets them (OSS: virtual_oss starts on the
 * system's device).
 *
 * Those programs run in a child process, one job after the other, so the
 * compositor never waits for them.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "waymaker.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __FreeBSD__
#include <sys/socket.h>
#include <sys/un.h>
#endif
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/util/log.h>

#include <WINGs/WAudio.h>
#include <WINGs/WCmdRun.h>
#include <WINGs/WBacklight.h>

#define VOLUME_STEP 5	/* percent */
#define SCREEN_STEP 5	/* percent */
#define KEYBOARD_STEP 10	/* percent, or one level of a keyboard with few */
#define QUEUE 32

enum action {
	VOLUME_UP, VOLUME_DOWN, VOLUME_MUTE, MIC_MUTE,
	SCREEN_UP, SCREEN_DOWN, KEYBOARD_UP, KEYBOARD_DOWN, KEYBOARD_TOGGLE
};

/* --- the jobs of the child process ------------------------------------------ */

enum job_kind { JOB_VOLUME, JOB_MUTE, JOB_MIC_MUTE, JOB_BRIGHTNESS, JOB_SOUND_DEVICES };

struct job {
	enum job_kind kind;
	int steps;	/* JOB_VOLUME: how many VOLUME_STEPs, up or down */
	int loudest;	/* JOB_VOLUME: the most it goes up to, in percent */
	char subsystem[16], device[128];	/* JOB_BRIGHTNESS: through logind */
	int value;
};

static struct {
	struct wm_server *server;
	struct job queue[QUEUE];
	int head, count;
	bool running;	/* queue[head] runs */
	pid_t pid;
	int fd;
	struct wl_event_source *source;
	char out[128];
	size_t len;
} jobs = { .fd = -1 };

/* the default output's (AUDIO_OUTPUT) or input's volume and mute now; false: no sound to read */
static bool sound_now(AudioKind kind, AudioDevice *out)
{
	static AudioState s;	/* large: not on the stack */
	const AudioDevice *d;

	if (!audio_read(&s, 0) || (d = audio_default(&s, kind)) == NULL)
		return false;
	*out = *d;
	return true;
}

/* in the child: does the job, writes "percent muted" for the display */
static void job_child(const struct job *job, int fd)
{
	char line[64] = "";
	int v, now;
	AudioDevice d;

	switch (job->kind) {
	case JOB_VOLUME:
		if (!sound_now(AUDIO_OUTPUT, &d))
			break;
		now = v = d.volume;
		/* to the next multiple of the step, then by steps */
		if (job->steps > 0)
			v = (v / VOLUME_STEP + job->steps) * VOLUME_STEP;
		else
			v = ((v + VOLUME_STEP - 1) / VOLUME_STEP + job->steps) * VOLUME_STEP;
		/* never up past the most; above it already (set elsewhere): kept there */
		if (job->steps > 0 && v > job->loudest)
			v = now > job->loudest ? now : job->loudest;
		v = v < 0 ? 0 : v;
		audio_set_volume(AUDIO_OUTPUT, d.name, v);
		/* changing the volume unmutes */
		if (v > 0 && d.mute && audio_set_mute(AUDIO_OUTPUT, d.name, 0))
			d.mute = 0;
		snprintf(line, sizeof(line), "%d %d\n", v, d.mute);
		break;
	case JOB_MUTE:
	case JOB_MIC_MUTE: {
		AudioKind kind = job->kind == JOB_MUTE ? AUDIO_OUTPUT : AUDIO_INPUT;

		if (!sound_now(kind, &d))
			break;
		audio_toggle_mute(kind, d.name);
		if (sound_now(kind, &d))
			snprintf(line, sizeof(line), "%d %d\n", d.volume, d.mute);
		break;
	}
	case JOB_SOUND_DEVICES:
		audio_restore_defaults();
		break;
	case JOB_BRIGHTNESS: {
		char value[16];
		const char *args[] = { "call", "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
				       "org.freedesktop.login1.Session", "SetBrightness", "ssu", job->subsystem,
				       job->device, value, NULL };
		int status = 0;
		char *out;

		snprintf(value, sizeof(value), "%d", job->value);
		out = cmd_run("busctl", args, 1, &status);
		if (status != 0)
			snprintf(line, sizeof(line), "error %s\n", out ? out : "busctl");
		free(out);
		break;
	}
	}
	if (*line && write(fd, line, strlen(line)) < 0)
		_exit(1);
	_exit(0);
}

static void job_start_next(void);

/* the child is done: what it wrote to the display, the next job */
static void job_done(void)
{
	struct job job = jobs.queue[jobs.head];
	int v, m;

	wl_event_source_remove(jobs.source);
	jobs.source = NULL;
	close(jobs.fd);
	jobs.fd = -1;
	while (waitpid(jobs.pid, NULL, 0) < 0 && errno == EINTR)
		;
	jobs.out[jobs.len] = 0;
	jobs.head = (jobs.head + 1) % QUEUE;
	jobs.count--;
	jobs.running = false;
	if (strncmp(jobs.out, "error ", 6) == 0)
		wlr_log(WLR_ERROR, "brightness of %s: %s", job.device, jobs.out + 6);
	else if (sscanf(jobs.out, "%d %d", &v, &m) == 2 && v >= 0)
		osd_show(jobs.server, job.kind == JOB_MIC_MUTE ? OSD_MICROPHONE : OSD_VOLUME, v, m != 0);
	job_start_next();
}

static int job_readable(int fd, uint32_t mask, void *data)
{
	ssize_t n;

	(void)data;
	if (mask & WL_EVENT_READABLE) {
		n = read(fd, jobs.out + jobs.len, sizeof(jobs.out) - 1 - jobs.len);
		if (n > 0) {
			jobs.len += (size_t)n;
			if (jobs.len < sizeof(jobs.out) - 1)
				return 0;
		} else if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
			return 0;
		}
	}
	job_done();
	return 0;
}

static void job_start_next(void)
{
	int pipefd[2];
	pid_t pid;

	if (jobs.running || jobs.count == 0)
		return;
	if (pipe(pipefd) < 0)
		goto failed;
	pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		goto failed;
	}
	if (pid == 0) {
		sigset_t none;

		/* the event loop blocks the signals it reads; pactl and busctl must not inherit that */
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		close(pipefd[0]);
		/* pactl and busctl get nothing of ours but the pipe */
		child_close_fds(pipefd[1]);
		job_child(&jobs.queue[jobs.head], pipefd[1]);
	}
	close(pipefd[1]);
	fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
	jobs.pid = pid;
	jobs.fd = pipefd[0];
	jobs.len = 0;
	jobs.running = true;
	jobs.source = wl_event_loop_add_fd(wl_display_get_event_loop(jobs.server->display), jobs.fd,
					   WL_EVENT_READABLE, job_readable, NULL);
	if (jobs.source == NULL) {
		/* nothing to watch it with: wait for it here */
		close(jobs.fd);
		jobs.fd = -1;
		while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
			;
		jobs.running = false;
		goto failed;
	}
	return;
failed:
	wlr_log_errno(WLR_ERROR, "media keys");
	jobs.head = (jobs.head + 1) % QUEUE;
	jobs.count--;
	job_start_next();
}

/* queued; a volume step or a brightness after one not started yet joins it (a key held) */
static void job_add(const struct job *job)
{
	if (jobs.count > (jobs.running ? 1 : 0)) {
		struct job *last = &jobs.queue[(jobs.head + jobs.count - 1) % QUEUE];

		if (job->kind == JOB_VOLUME && last->kind == JOB_VOLUME) {
			last->steps += job->steps;
			return;
		}
		if (job->kind == JOB_BRIGHTNESS && last->kind == JOB_BRIGHTNESS &&
		    strcmp(job->device, last->device) == 0) {
			last->value = job->value;
			return;
		}
	}
	if (jobs.count == QUEUE)
		return;
	jobs.queue[(jobs.head + jobs.count) % QUEUE] = *job;
	jobs.count++;
	job_start_next();
}

/* --- lights: the screen and the keyboard ------------------------------------ */

struct light {
	const char *subsystem;	/* "backlight", "leds" */
	char device[128];
	int max, target;
	bool found, pending;	/* target written through logind, maybe not yet there */
	int saved;	/* the keyboard's before XF86KbdLightOnOff turned it off */
};

static struct light screen = { .subsystem = "backlight" };
static struct light keyboard = { .subsystem = "leds" };

static int read_int(const char *subsystem, const char *device, const char *file)
{
	char path[PATH_MAX], buf[32] = "";
	FILE *f;

	snprintf(path, sizeof(path), "/sys/class/%s/%s/%s", subsystem, device, file);
	f = fopen(path, "r");
	if (f == NULL)
		return -1;
	if (fgets(buf, sizeof(buf), f) == NULL)
		buf[0] = 0;
	fclose(f);
	return *buf ? atoi(buf) : -1;
}

/* the screen's backlight and the keyboard's light, found as WPrefs finds them (WBacklight.h) */
static bool find_screen(void)
{
	screen.found = WMLightFind(WMLightScreen, screen.device, sizeof(screen.device), &screen.max);
	return screen.found && screen.max > 0;
}

static bool find_keyboard(void)
{
	keyboard.found = WMLightFind(WMLightKeyboard, keyboard.device, sizeof(keyboard.device), &keyboard.max);
	return keyboard.found && keyboard.max > 0;
}

/* what it is now: what was asked last while that is on its way, else what /sys says */
static int light_now(struct light *l)
{
	int v;

	if (l->pending && jobs.count > 0)
		return l->target;
	l->pending = false;
	v = read_int(l->subsystem, l->device, "brightness");
	return v < 0 ? 0 : v;
}

static void light_set(struct light *l, int value)
{
	char path[PATH_MAX], text[16];
	int fd, n;

	l->target = value;
	snprintf(path, sizeof(path), "/sys/class/%s/%s/brightness", l->subsystem, l->device);
	n = snprintf(text, sizeof(text), "%d", value);
	fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		bool ok = write(fd, text, (size_t)n) == n;

		close(fd);
		if (ok)
			return;
	}
	/* not the user's to write: logind, for the user of the session */
	{
		struct job job = { .kind = JOB_BRIGHTNESS, .value = value };

		snprintf(job.subsystem, sizeof(job.subsystem), "%s", l->subsystem);
		snprintf(job.device, sizeof(job.device), "%s", l->device);
		l->pending = true;
		job_add(&job);
	}
}

static int percent_of(const struct light *l, int value)
{
	return (int)(((long)value * 100 + l->max / 2) / l->max);
}

/* by steps of step percent, to their multiples; the screen never off */
static void light_step(struct light *l, int direction, int step, bool keep_lit, enum wm_osd_kind kind)
{
	int now = light_now(l), pct = percent_of(l, now), want, value;
	int lowest = keep_lit ? (l->max + 99) / 100 : 0;

	if (l->max <= 100 / step) {
		/* few levels (a keyboard with 3): one at a time */
		value = now + direction;
	} else {
		want = direction > 0 ? (pct / step + 1) * step : ((pct + step - 1) / step - 1) * step;
		want = want < 0 ? 0 : want > 100 ? 100 : want;
		value = (int)(((long)want * l->max + 50) / 100);
	}
	if (value < lowest)
		value = lowest;
	if (value > l->max)
		value = l->max;
	if (value != now)
		light_set(l, value);
	osd_show(jobs.server, kind, percent_of(l, value), false);
}

/* the screen's light in percent, -1: no backlight (idle.c dims it) */
int mediakeys_screen_percent(void)
{
	if (!find_screen())
		return WMLightGet(WMLightScreen);	/* the BSDs' programs */
	return percent_of(&screen, light_now(&screen));
}

/* the screen's light set (idle.c: dimmed, and back); never black */
void mediakeys_screen_set_percent(int percent)
{
	int value;

	if (!find_screen()) {
		WMLightSet(WMLightScreen, percent);
		return;
	}
	value = (int)(((long)percent * screen.max + 50) / 100);
	if (value < 1)
		value = 1;
	if (value > screen.max)
		value = screen.max;
	if (value != light_now(&screen))
		light_set(&screen, value);
}

/*
 * idle.c: the light before dimming, exactly (a percent rounds a fine one),
 * and back. Written again even when it reads as there already: a driver
 * may tell what it was last asked rather than what shows, and a panel off
 * may not have taken what it was asked.
 */
static struct {
	bool kept;
	int value;	/* /sys's, else a percent (the BSDs' programs) */
} kept_screen;

bool mediakeys_screen_keep(void)
{
	if (find_screen())
		kept_screen.value = light_now(&screen);
	else
		kept_screen.value = WMLightGet(WMLightScreen);
	kept_screen.kept = kept_screen.value > 0;
	return kept_screen.kept;
}

void mediakeys_screen_restore(void)
{
	if (!kept_screen.kept)
		return;
	kept_screen.kept = false;
	if (!find_screen()) {
		WMLightSet(WMLightScreen, kept_screen.value);
		return;
	}
	light_set(&screen, kept_screen.value > screen.max ? screen.max : kept_screen.value);
}

/*
 * Without /sys (the BSDs): the system's own programs set it (backlight(8),
 * wsconsctl(8): WBacklight.h), in percent; false when none answers. The
 * system takes the nearest of the hardware's levels and tells that one:
 * asked 55, it may tell 54, and 54 a step up is 55 again, the light never
 * brighter. What was asked last stands for it while the light reads less
 * than a step off it.
 */
static bool program_light_step(WMLightKind kind, int direction, int step, bool keep_lit, enum wm_osd_kind osd)
{
	static int asked[2] = { -1, -1 };	/* [screen, keyboard] */
	int pct = WMLightGet(kind), want, *last = &asked[kind == WMLightScreen ? 0 : 1];

	if (pct < 0)
		return false;
	if (*last >= 0 && abs(pct - *last) < step)
		pct = *last;
	want = direction > 0 ? (pct / step + 1) * step : ((pct + step - 1) / step - 1) * step;
	want = want < (keep_lit ? 1 : 0) ? (keep_lit ? 1 : 0) : want > 100 ? 100 : want;
	*last = WMLightSet(kind, want) ? want : -1;
	osd_show(jobs.server, osd, want, false);
	return true;
}

/* --- the keys ------------------------------------------------------------------ */

static bool act(enum action a)
{
	struct job job = { 0 };

	switch (a) {
	case VOLUME_UP:
	case VOLUME_DOWN:
	case VOLUME_MUTE:
	case MIC_MUTE:
		/* no sound server, no OSS (/dev/sndstat): the key goes to the client */
		if (!cmd_have("pactl") && access("/dev/sndstat", R_OK) != 0)
			return false;
		job.kind = a == VOLUME_MUTE ? JOB_MUTE : a == MIC_MUTE ? JOB_MIC_MUTE : JOB_VOLUME;
		job.steps = a == VOLUME_UP ? 1 : -1;
		job.loudest = defaults_bool("AllowVolumeAbove100", false) ? 150 : 100;
		job_add(&job);
		return true;
	case SCREEN_UP:
	case SCREEN_DOWN:
		if (!find_screen())
			return program_light_step(WMLightScreen, a == SCREEN_UP ? 1 : -1, SCREEN_STEP, true, OSD_BRIGHTNESS);
		light_step(&screen, a == SCREEN_UP ? 1 : -1, SCREEN_STEP, true, OSD_BRIGHTNESS);
		return true;
	case KEYBOARD_UP:
	case KEYBOARD_DOWN:
		if (!find_keyboard())
			return program_light_step(WMLightKeyboard, a == KEYBOARD_UP ? 1 : -1, KEYBOARD_STEP, false,
						  OSD_KEYBOARD_LIGHT);
		light_step(&keyboard, a == KEYBOARD_UP ? 1 : -1, KEYBOARD_STEP, false, OSD_KEYBOARD_LIGHT);
		return true;
	case KEYBOARD_TOGGLE: {
		int now;

		if (!find_keyboard()) {
			int pct = WMLightGet(WMLightKeyboard);

			if (pct < 0)
				return false;
			if (pct > 0)
				keyboard.saved = pct;
			WMLightSet(WMLightKeyboard, pct > 0 ? 0 : keyboard.saved > 0 ? keyboard.saved : 50);
			osd_show(jobs.server, OSD_KEYBOARD_LIGHT, pct > 0 ? 0 : keyboard.saved > 0 ? keyboard.saved : 50, false);
			return true;
		}
		now = light_now(&keyboard);
		if (now > 0) {
			keyboard.saved = now;
			light_set(&keyboard, 0);
		} else {
			light_set(&keyboard, keyboard.saved > 0 ? keyboard.saved : (keyboard.max + 1) / 2);
		}
		osd_show(jobs.server, OSD_KEYBOARD_LIGHT, percent_of(&keyboard, keyboard.target), false);
		return true;
	}
	}
	return false;
}

/* held: again at the keyboard's repeat rate */
static struct {
	uint32_t keycode;
	enum action action;
	int rate;	/* a second */
	struct wl_event_source *timer;
} held;

static int repeat_tick(void *data)
{
	(void)data;
	if (held.keycode == 0 || held.rate <= 0)
		return 0;
	act(held.action);
	wl_event_source_timer_update(held.timer, 1000 / held.rate > 0 ? 1000 / held.rate : 1);
	return 0;
}

#ifdef __FreeBSD__
/* --- FreeBSD: a ThinkPad's brightness keys through devd(8) ------------------------- */

#define DEVD_SOCKET "/var/run/devd.seqpacket.pipe"
#define DEVD_RETRY 10000	/* ms: devd restarted, or not yet running */

static struct {
	int fd;
	struct wl_event_source *source, *retry;
} devd = { .fd = -1 };

static void devd_open(void);

/* "!system=ACPI subsystem=IBM type=\_SB_.PCI0.LPC_.EC__.HKEY notify=0x10": Fn+Home, 0x11 Fn+End */
static void devd_event(const char *line)
{
	const char *n;

	if (strncmp(line, "!system=ACPI ", 13) != 0 || strstr(line, " subsystem=IBM ") == NULL ||
	    (n = strstr(line, " notify=")) == NULL)
		return;
	switch (strtol(n + 8, NULL, 0)) {
	case 0x10: act(SCREEN_UP); break;
	case 0x11: act(SCREEN_DOWN); break;
	default: break;
	}
}

static int devd_readable(int fd, uint32_t mask, void *data)
{
	char buf[1024];
	ssize_t n;

	(void)data;
	while ((n = recv(fd, buf, sizeof(buf) - 1, 0)) > 0) {
		buf[n] = 0;
		devd_event(buf);
	}
	if ((mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) || n == 0) {
		/* devd went away: again later */
		wl_event_source_remove(devd.source);
		devd.source = NULL;
		close(devd.fd);
		devd.fd = -1;
		if (devd.retry)
			wl_event_source_timer_update(devd.retry, DEVD_RETRY);
	}
	return 0;
}

static int devd_retry(void *data)
{
	(void)data;
	devd_open();
	return 0;
}

static void devd_open(void)
{
	struct wl_event_loop *loop = wl_display_get_event_loop(jobs.server->display);
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);

	if (devd.retry == NULL)
		devd.retry = wl_event_loop_add_timer(loop, devd_retry, NULL);
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", DEVD_SOCKET);
	if (fd >= 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 && fcntl(fd, F_SETFL, O_NONBLOCK) == 0 &&
	    connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
	    (devd.source = wl_event_loop_add_fd(loop, fd, WL_EVENT_READABLE, devd_readable, NULL)) != NULL) {
		devd.fd = fd;
		return;
	}
	if (fd >= 0)
		close(fd);
	if (devd.retry)
		wl_event_source_timer_update(devd.retry, DEVD_RETRY);
}
#endif

/* the server the jobs and the OSD belong to: before any key, idle.c dims the screen through here */
void mediakeys_init(struct wm_server *server)
{
	jobs.server = server;
#ifdef __FreeBSD__
	devd_open();	/* a ThinkPad's brightness keys */
#endif
}

/* the session's start: the sound devices the user chose last, where the system forgets them (OSS) */
void mediakeys_sound_restore(void)
{
	struct job job = { .kind = JOB_SOUND_DEVICES };

	job_add(&job);
}

bool mediakeys_press(struct wm_server *server, struct wlr_keyboard *kb, uint32_t keycode, xkb_keysym_t sym)
{
	enum action a;
	bool repeats = true;

	switch (sym) {
	case XKB_KEY_XF86AudioRaiseVolume: a = VOLUME_UP; break;
	case XKB_KEY_XF86AudioLowerVolume: a = VOLUME_DOWN; break;
	case XKB_KEY_XF86AudioMute: a = VOLUME_MUTE; repeats = false; break;
	case XKB_KEY_XF86AudioMicMute: a = MIC_MUTE; repeats = false; break;
	case XKB_KEY_XF86MonBrightnessUp: a = SCREEN_UP; break;
	case XKB_KEY_XF86MonBrightnessDown: a = SCREEN_DOWN; break;
	case XKB_KEY_XF86KbdBrightnessUp: a = KEYBOARD_UP; break;
	case XKB_KEY_XF86KbdBrightnessDown: a = KEYBOARD_DOWN; break;
	case XKB_KEY_XF86KbdLightOnOff: a = KEYBOARD_TOGGLE; repeats = false; break;
	default:
		return false;
	}
	if (!act(a))
		return false;
	if (repeats && kb && kb->repeat_info.rate > 0) {
		if (held.timer == NULL)
			held.timer = wl_event_loop_add_timer(wl_display_get_event_loop(server->display), repeat_tick,
							     NULL);
		if (held.timer) {
			held.keycode = keycode;
			held.action = a;
			held.rate = kb->repeat_info.rate;
			wl_event_source_timer_update(held.timer, kb->repeat_info.delay > 0 ? kb->repeat_info.delay : 1);
		}
	}
	return true;
}

void mediakeys_release(uint32_t keycode)
{
	if (held.keycode == 0 || keycode != held.keycode)
		return;
	held.keycode = 0;
	if (held.timer)
		wl_event_source_timer_update(held.timer, 0);
}
