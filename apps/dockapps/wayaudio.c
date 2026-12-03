/*
 * wayaudio.c -- the volume in the Dock, and a mixer
 *
 * The tile shows the default output's and input's volume. On it the wheel
 * turns the output up or down, the middle button mutes it, a click opens
 * the mixer: every output and input (which one is the default, mute,
 * volume), every program playing or recording (volume, mute, the device it
 * goes to). In the mixer a click on a bar sets the volume there, the wheel
 * over a row turns it up or down, M mutes, the dot of a device makes it
 * the default, the device of a program moves it to the next one. The
 * mixer can be resized; what it shows grows with it.
 *
 * Through pactl (audio.c): PulseAudio, or PipeWire with its pulse server.
 * A change shows at once: it is made here first, sent to the server a
 * moment later (turns of the wheel together), and what the server says is
 * read again only once the hand has stopped. pactl subscribe tells about
 * changes made elsewhere.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WAudio.h>
#include "audioface.h"
#include <WINGs/WDockApp.h>
#include "sysmon.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <WINGs/WUtil.h>

#define STEP 5	/* % a turn of the wheel */
#define POLL_MS 1000	/* without pactl subscribe */
#define SETTLE_MS 80	/* events come in bursts: one read after them */
#define SEND_MS 30	/* turns of the wheel within this go to the server as one */
#define QUIET_S 0.6	/* after a change here, the server's (older) state is not read meanwhile */

static struct {
	DockApp *app;
	AudioState st;
	AudioHits hits;
	DockWindow *window;
	int subscribed;	/* pactl subscribe runs */
	WMHandlerID input, settle, send;
	double quietUntil;
	struct {	/* the volume to send */
		int active, stream, item, volume;
		AudioKind dir;
	} pending;
} au;

static int window_open(void)
{
	return au.window && dockwindow_visible(au.window);
}

static void redraw(void)
{
	if (au.app)
		dockapp_redraw(au.app);
	if (window_open())
		dockwindow_redraw(au.window);
}

static void settled(void *data);

static void refresh(void)
{
	double wait = au.quietUntil - sys_now();

	if (wait > 0) {
		/* a change of ours on its way: the server's answer later */
		if (au.settle == NULL)
			au.settle = WMAddTimerHandler((int)(wait * 1000) + 1, settled, NULL);
		return;
	}
	audio_read(&au.st, window_open());
	redraw();
}

static void settled(void *data)
{
	(void)data;
	au.settle = NULL;
	refresh();
}

/*
 * pactl subscribe wrote: refresh once the burst is over, when it was about
 * what is shown (the pactl runs of a reading are clients coming and going:
 * refreshed on those, it would read again for ever)
 */
static void subscribed(int fd, int mask, void *data)
{
	int shown = audio_subscribe_read();

	(void)fd;
	(void)mask;
	(void)data;
	if (shown < 0) {
		/* it ended: the server went away; polled until it is back */
		WMDeleteInputHandler(au.input);
		au.input = NULL;
		audio_subscribe_stop();
		au.subscribed = 0;
		shown = 1;	/* read now what the end may have hidden */
	}
	if (shown && au.settle == NULL)
		au.settle = WMAddTimerHandler(SETTLE_MS, settled, NULL);
}

static void subscribe(void)
{
	int fd = audio_subscribe();

	if (fd < 0)
		return;
	au.input = WMAddInputHandler(fd, WIReadMask, subscribed, NULL);
	au.subscribed = au.input != NULL;
}

/* --- changes: here first, then to the server ------------------------------------- */

static AudioDevice *device_of(AudioKind dir, int item)
{
	if (dir == AUDIO_OUTPUT)
		return item >= 0 && item < au.st.nsinks ? &au.st.sinks[item] : NULL;
	return item >= 0 && item < au.st.nsources ? &au.st.sources[item] : NULL;
}

static AudioStream *stream_of(AudioKind dir, int item)
{
	if (dir == AUDIO_OUTPUT)
		return item >= 0 && item < au.st.nplays ? &au.st.plays[item] : NULL;
	return item >= 0 && item < au.st.nrecs ? &au.st.recs[item] : NULL;
}

static int *volume_ref(AudioKind dir, int stream, int item)
{
	AudioStream *s = stream ? stream_of(dir, item) : NULL;
	AudioDevice *d = stream ? NULL : device_of(dir, item);

	return s ? &s->volume : d ? &d->volume : NULL;
}

static void changed(void)
{
	au.quietUntil = sys_now() + QUIET_S;
	redraw();
}

/* the volume waiting to be sent goes now */
static void send_now(void *data)
{
	(void)data;
	au.send = NULL;
	if (!au.pending.active)
		return;
	au.pending.active = 0;
	if (au.pending.stream) {
		AudioStream *s = stream_of(au.pending.dir, au.pending.item);

		if (s)
			audio_set_stream_volume(au.pending.dir, s->index, au.pending.volume);
	} else {
		AudioDevice *d = device_of(au.pending.dir, au.pending.item);

		if (d)
			audio_set_volume(au.pending.dir, d->name, au.pending.volume);
	}
	au.quietUntil = sys_now() + QUIET_S;
}

static void set_volume(AudioKind dir, int stream, int item, int percent)
{
	int *v = volume_ref(dir, stream, item);

	if (v == NULL)
		return;
	percent = percent < 0 ? 0 : percent > 150 ? 150 : percent;
	/* another control: the one before goes first */
	if (au.pending.active && (au.pending.dir != dir || au.pending.stream != stream || au.pending.item != item))
		send_now(NULL);
	*v = percent;
	au.pending.active = 1;
	au.pending.dir = dir;
	au.pending.stream = stream;
	au.pending.item = item;
	au.pending.volume = percent;
	if (au.send == NULL)
		au.send = WMAddTimerHandler(SEND_MS, send_now, NULL);
	changed();
}

static void turn(AudioKind dir, int stream, int item, int up)
{
	int *v = volume_ref(dir, stream, item);

	if (v)
		/* to the next multiple of the step, as the keys of a mixer do */
		set_volume(dir, stream, item, up ? (*v / STEP + 1) * STEP : (*v + STEP - 1) / STEP * STEP - STEP);
}

static void toggle_mute(AudioKind dir, int stream, int item)
{
	if (stream) {
		AudioStream *s = stream_of(dir, item);

		if (s == NULL)
			return;
		s->mute = !s->mute;
		changed();
		audio_toggle_stream_mute(dir, s->index);
	} else {
		AudioDevice *d = device_of(dir, item);

		if (d == NULL)
			return;
		d->mute = !d->mute;
		changed();
		audio_toggle_mute(dir, d->name);
	}
	changed();
}

static void make_default(AudioKind dir, int item)
{
	AudioDevice *list = dir == AUDIO_OUTPUT ? au.st.sinks : au.st.sources;
	int n = dir == AUDIO_OUTPUT ? au.st.nsinks : au.st.nsources, i;

	if (item < 0 || item >= n)
		return;
	for (i = 0; i < n; i++)
		list[i].isDefault = i == item;
	changed();
	audio_set_default(dir, list[item].name);
	changed();
}

/* a program to the next device of its kind */
static void move_next(AudioKind dir, int item)
{
	AudioStream *s = stream_of(dir, item);
	const AudioDevice *list = dir == AUDIO_OUTPUT ? au.st.sinks : au.st.sources;
	int n = dir == AUDIO_OUTPUT ? au.st.nsinks : au.st.nsources, i;

	if (s == NULL || n < 2)
		return;
	for (i = 0; i < n && list[i].index != s->device; i++)
		;
	s->device = list[(i + 1) % n].index;
	changed();
	audio_move_stream(dir, s->index, s->device);
	changed();
}

/* --- the mixer ---------------------------------------------------------------------- */

static void draw_window(DockWindow *w, Canvas *cv, void *data)
{
	(void)w;
	(void)data;
	audioface_window(cv, &au.st, &au.hits);
}

/* the bar held: the volume follows the pointer along it until the button is let go */
static struct {
	int active;
	AudioHit bar;
} held;

static void window_drag(DockWindow *w, int x, int y, int released, void *data)
{
	int v;

	(void)w;
	(void)y;
	(void)data;
	if (!held.active)
		return;
	v = (int)((x - held.bar.x) * AUDIO_BAR_MAX / held.bar.w + 0.5);
	set_volume(held.bar.dir, held.bar.stream, held.bar.item, v < 0 ? 0 : v > AUDIO_BAR_MAX ? AUDIO_BAR_MAX : v);
	if (released) {
		held.active = 0;
		send_now(NULL);	/* the last one at once */
	}
}

static int window_button(DockWindow *w, unsigned button, int x, int y, void *data)
{
	const AudioHit *h = audioface_hit(&au.hits, x, y);

	(void)w;
	(void)data;
	if (h == NULL)
		return button < 4 || button > 7;	/* the wheel between the rows: not taken */
	if (button == 1 && h->kind == AUDIO_HIT_VOLUME) {
		held.active = 1;
		held.bar = *h;
	}
	if (button == 4 || button == 5) {
		/* the wheel over a row: louder up, softer down */
		turn(h->dir, h->stream, h->item, button == 4);
		return 1;
	}
	if (button != 1)
		return button < 6 || button > 7;
	switch (h->kind) {
	case AUDIO_HIT_DEFAULT:
		make_default(h->dir, h->item);
		break;
	case AUDIO_HIT_MUTE:
		toggle_mute(h->dir, h->stream, h->item);
		break;
	case AUDIO_HIT_VOLUME:
		set_volume(h->dir, h->stream, h->item, (int)((x - h->x) * AUDIO_BAR_MAX / h->w + 0.5));
		break;
	case AUDIO_HIT_MOVE:
		move_next(h->dir, h->item);
		break;
	default:
		break;
	}
	return 1;
}

/* Ctrl +: the text larger in the same window, never scrolled */
static double window_max_zoom(DockWindow *w, unsigned width, unsigned height, void *data)
{
	(void)w;
	(void)data;
	return audioface_max_zoom(&au.st, width, height);
}

static const DockWindowSpec window_spec = {
	"WayAudio", N_("Audio Mixer"), AUDIO_WINDOW_WIDTH, 0, 1, 0, draw_window, window_button, NULL, NULL, window_drag,
	NULL, window_max_zoom, NULL,
};

/* --- the tile ------------------------------------------------------------------------- */

static void draw_tile(DockApp *app, Canvas *cv, void *data)
{
	(void)data;
	au.app = app;
	audioface_tile(cv, &au.st);
}

static int default_item(AudioKind dir)
{
	const AudioDevice *d = audio_default(&au.st, dir);

	if (d == NULL)
		return -1;
	return (int)(d - (dir == AUDIO_OUTPUT ? au.st.sinks : au.st.sources));
}

static void tile_button(DockApp *app, unsigned button, double x, double y, void *data)
{
	int out = default_item(AUDIO_OUTPUT);

	(void)x;
	(void)y;
	(void)data;
	au.app = app;
	if (button == 1) {
		if (window_open()) {
			dockwindow_hide(au.window);
			return;
		}
		audio_read(&au.st, 1);
		if (au.window == NULL) {
			DockWindowSpec spec = window_spec;

			/* as tall as what it lists now; resized, all of it follows */
			spec.title = window_spec.title;
			spec.height = audioface_height(&au.st);
			au.window = dockwindow_create(app, &spec);
		}
		if (au.window) {
			dockwindow_show(au.window);
			dockwindow_redraw(au.window);
		}
		return;
	}
	if (out < 0)
		return;
	if (button == 2)
		toggle_mute(AUDIO_OUTPUT, 0, out);
	else if (button == 4 || button == 5)
		turn(AUDIO_OUTPUT, 0, out, button == 4);
}

static void tick(DockApp *app, void *data)
{
	static int ticks;

	(void)data;
	au.app = app;
	if (!au.subscribed)
		subscribe();
	/* subscribed, events refresh it: this only catches what they missed, every 10 s */
	if (!au.subscribed || ++ticks % 10 == 0)
		refresh();
}

/* pactl subscribe ends with us, however we end */
static void stop_subscriber(void)
{
	audio_subscribe_stop();
}

static void terminated(int sig)
{
	audio_subscribe_stop();	/* kill, waitpid, close: safe in a handler */
	signal(sig, SIG_DFL);
	raise(sig);
}

extern const WMCatalog AppsCatalogs[];

int main(int argc, char **argv)
{
	DockAppSpec spec;
	int i, r;

	WMAddCatalogs(AppsCatalogs);	/* the texts in the language of the session */

	for (i = 1; i < argc; i++)
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf(_("Usage: %s\n"
			       "The volume in the Dock: the wheel turns the output up and down, the\n"
			       "middle button mutes it, a click opens the mixer (outputs and inputs,\n"
			       "the default of each, the programs playing and recording, their volume,\n"
			       "mute and device). Needs pactl (PulseAudio, or PipeWire's pulse server).\n"),
			       argv[0]);
			return EXIT_SUCCESS;
		}
	atexit(stop_subscriber);
	signal(SIGTERM, terminated);
	signal(SIGHUP, terminated);
	signal(SIGINT, terminated);
	audio_read(&au.st, 0);
	memset(&spec, 0, sizeof(spec));
	spec.name = "WayAudio";
	spec.title = N_("Audio");
	spec.draw = draw_tile;
	spec.button = tile_button;
	spec.tick = tick;
	spec.interval_ms = POLL_MS;
	r = dockapp_run(&argc, argv, &spec);
	audio_subscribe_stop();
	return r;
}
