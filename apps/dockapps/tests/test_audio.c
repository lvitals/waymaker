/*
 * test_audio.c -- the sound (WAudio.h of libwings): pactl's JSON read, the
 * balance and the level; wayaudio: the tile and the mixer drawn,
 * where the mixer's clicks go
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <WINGs/WAudio.h>
#include "../audioface.h"
#include "../clockface.h"
#include "test.h"
#include <math.h>

static const char info[] = "{\"server_name\":\"PulseAudio (on PipeWire 1.6.11)\","
	"\"default_sink_name\":\"usb.out\",\"default_source_name\":\"usb.in\"}";

/* volumes in pactl's units (65536 = 100%), ports with their own "name" to be skipped */
static const char sinks[] = "[{\"index\":76,\"name\":\"pci.out\",\"description\":\"\\u00c1udio interno Est\\u00e9reo\","
	"\"mute\":false,\"volume\":{\"front-left\":{\"value\":27480,\"value_percent\":\"42%\"},"
	"\"front-right\":{\"value\":26214,\"value_percent\":\"40%\"}},\"balance\":0.00,"
	"\"ports\":[{\"name\":\"analog-output-speaker\"}],\"properties\":{\"alsa.card\":\"1\"}},"
	"{\"index\":80,\"name\":\"usb.out\",\"description\":\"USB Audio\",\"mute\":true,"
	"\"volume\":{\"mono\":{\"value\":65536}},\"ports\":[]}]";

static const char sources[] = "[{\"index\":77,\"name\":\"pci.out.monitor\",\"description\":\"Monitor\",\"mute\":false,"
	"\"volume\":{\"mono\":{\"value\":65536}}},"
	"{\"index\":78,\"name\":\"pci.in\",\"description\":\"Microfone\",\"mute\":false,\"volume\":{\"mono\":{\"value\":32768}}},"
	"{\"index\":81,\"name\":\"usb.in\",\"description\":\"USB Mic\",\"mute\":false,\"volume\":{\"mono\":{\"value\":45875}}}]";

static const char playing[] = "[{\"index\":120,\"sink\":76,\"mute\":false,\"volume\":{\"front-left\":{\"value\":65536},"
	"\"front-right\":{\"value\":65536}},\"properties\":{\"application.name\":\"Firefox\",\"media.name\":\"AudioStream\"}},"
	"{\"index\":121,\"sink\":80,\"mute\":true,\"volume\":{\"mono\":{\"value\":19661}},"
	"\"properties\":{\"application.process.binary\":\"mpv\",\"media.name\":\"m\\u00fasica.mp3\",\"media.role\":\"music\",\"media.filename\":\"/m/m\\u00fasica.mp3\",\"waymaker.speaker\":\"front-left\"}},"
	"{\"index\":122,\"sink\":80,\"mute\":false,\"volume\":{\"mono\":{\"value\":65536}},"
	"\"properties\":{\"application.name\":\"PulseAudio Volume Control\",\"media.name\":\"Peak detect\"}}]";

static const char recording[] = "[{\"index\":130,\"source\":81,\"mute\":false,\"volume\":{\"mono\":{\"value\":65536}},"
	"\"properties\":{\"application.name\":\"OBS\"}}]";

static void testParse(void)
{
	static AudioState s;
	const AudioDevice *d;

	audio_parse(&s, info, sinks, sources, playing, recording);
	CHECK(s.ok);
	CHECK_INT(s.nsinks, 2);
	CHECK_INT(s.sinks[0].index, 76);
	CHECK(strcmp(s.sinks[0].name, "pci.out") == 0);
	CHECK(strcmp(s.sinks[0].desc, "\xc3\x81udio interno Est\xc3\xa9reo") == 0);	/* UTF-8 as it came */
	CHECK_INT(s.sinks[0].volume, 42);	/* the louder channel */
	CHECK(!s.sinks[0].mute && !s.sinks[0].isDefault);
	CHECK(s.sinks[1].mute && s.sinks[1].isDefault);
	CHECK_INT(s.sinks[1].volume, 100);
	/* the monitor of an output is not an input */
	CHECK_INT(s.nsources, 2);
	CHECK(strcmp(s.sources[0].name, "pci.in") == 0);
	CHECK_INT(s.sources[0].volume, 50);
	d = audio_default(&s, AUDIO_INPUT);
	CHECK(d != NULL && strcmp(d->name, "usb.in") == 0);
	d = audio_default(&s, AUDIO_OUTPUT);
	CHECK(d != NULL && d->index == 80);
	/* the programs, the level meter of a mixer left out */
	CHECK_INT(s.nplays, 2);
	CHECK(strcmp(s.plays[0].app, "Firefox") == 0);
	CHECK_INT(s.plays[0].device, 76);
	CHECK(strcmp(s.plays[1].app, "mpv") == 0);
	CHECK(strcmp(s.plays[1].media, "m\xc3\xbasica.mp3") == 0);
	CHECK(s.plays[1].mute);
	CHECK(strcmp(s.plays[1].binary, "mpv") == 0);
	CHECK(strcmp(s.plays[1].role, "music") == 0);
	CHECK(strcmp(s.plays[1].file, "/m/m\xc3\xbasica.mp3") == 0);
	CHECK(strcmp(s.plays[1].speaker, "front-left") == 0);
	CHECK(s.plays[0].role[0] == 0 && s.plays[0].speaker[0] == 0);
	CHECK_INT(s.plays[1].volume, 30);
	CHECK_INT(s.nrecs, 1);
	CHECK_INT(s.recs[0].device, 81);
	/* no server: nothing, not ok */
	audio_parse(&s, NULL, NULL, NULL, NULL, NULL);
	CHECK(!s.ok && s.nsinks == 0 && audio_default(&s, AUDIO_OUTPUT) == NULL);
	/* broken JSON does not crash */
	audio_parse(&s, "{\"default_sink_name\":", "[{\"name\":\"x\",", "[", "nul", "]");
	CHECK_INT(s.nplays, 0);
	audio_parse(&s, info, "[{\"name\":\"x\\", NULL, NULL, NULL);	/* cut inside an escape */
	/* quotes and backslashes escaped inside a string */
	audio_parse(&s, info, "[{\"index\":1,\"name\":\"q\",\"description\":\"a \\\"b\\\" \\\\c\","
		"\"volume\":{\"mono\":{\"value\":65536}}}]", NULL, NULL, NULL);
	CHECK_INT(s.nsinks, 1);
	CHECK(strcmp(s.sinks[0].desc, "a \"b\" \\c") == 0);
	CHECK_INT(s.sinks[0].volume, 100);
}

/* the balance read, the card of a device and its profiles */
static void testCards(void)
{
	static AudioState s;
	static const char balanced[] = "[{\"index\":5,\"name\":\"out\",\"description\":\"Out\",\"mute\":false,"
		"\"channel_map\":\"front-left,front-right\",\"balance\":-0.25,"
		"\"volume\":{\"front-left\":{\"value\":65536},\"front-right\":{\"value\":49152}},"
		"\"properties\":{\"device.id\":\"48\"}}]";
	static const char cards[] = "[{\"index\":54,\"name\":\"alsa_card.pci\",\"active_profile\":\"HiFi\","
		"\"properties\":{\"object.id\":\"48\",\"device.description\":\"Built-in Audio\"},"
		"\"profiles\":{\"off\":{\"description\":\"Off\",\"sinks\":0,\"sources\":0,\"available\":true},"
		"\"HiFi\":{\"description\":\"Play HiFi\",\"sinks\":5,\"sources\":2,\"available\":true},"
		"\"pro-audio\":{\"description\":\"Pro Audio\",\"sinks\":1,\"sources\":1,\"available\":false}}}]";
	const AudioCard *c;

	audio_parse(&s, info, balanced, NULL, NULL, NULL);
	audio_parse_cards(&s, cards);
	CHECK_INT(s.sinks[0].balance, -25);
	CHECK(strcmp(s.sinks[0].channelMap, "front-left,front-right") == 0);
	CHECK_INT(s.sinks[0].card, 48);
	CHECK_INT(s.ncards, 1);
	c = audio_card_of(&s, &s.sinks[0]);
	CHECK(c != NULL && strcmp(c->desc, "Built-in Audio") == 0 && strcmp(c->active, "HiFi") == 0);
	CHECK(c != NULL && c->nprofiles == 3);
	CHECK_INT(audio_profile_index(c, "HiFi"), 1);
	CHECK(c != NULL && !c->profiles[2].available && c->profiles[1].sinks == 5);
	CHECK_INT(audio_profile_index(c, "nope"), -1);
	audio_parse_cards(&s, NULL);
	CHECK(s.ncards == 0 && audio_card_of(&s, &s.sinks[0]) == NULL);
}

/* the channels of a balance, the level of samples */
static void testBalanceAndLevel(void)
{
	char v[8][12];
	unsigned char quiet[4] = { 128, 129, 127, 128 }, loud[3] = { 128, 0, 200 };

	CHECK_INT(audio_channel_volumes("front-left,front-right", 80, 0, v, 8), 2);
	CHECK(strcmp(v[0], "80%") == 0 && strcmp(v[1], "80%") == 0);
	audio_channel_volumes("front-left,front-right", 80, -50, v, 8);
	CHECK(strcmp(v[0], "80%") == 0 && strcmp(v[1], "40%") == 0);
	audio_channel_volumes("front-left,front-right", 80, 100, v, 8);
	CHECK(strcmp(v[0], "0%") == 0 && strcmp(v[1], "80%") == 0);
	/* the center and the bass stay */
	CHECK_INT(audio_channel_volumes("front-left,front-right,front-center,lfe,rear-left,rear-right", 60, 50, v, 8), 6);
	CHECK(strcmp(v[0], "30%") == 0 && strcmp(v[2], "60%") == 0 && strcmp(v[3], "60%") == 0 && strcmp(v[4], "30%") == 0 &&
	      strcmp(v[5], "60%") == 0);
	CHECK_INT(audio_channel_volumes("mono", 70, 40, v, 8), 1);
	CHECK(strcmp(v[0], "70%") == 0);
	CHECK_INT(audio_meter_level(quiet, sizeof(quiet)), 0);
	CHECK_INT(audio_meter_level(loud, sizeof(loud)), 100);
	CHECK_INT(audio_meter_level(loud + 2, 1), 56);
}

/* the level shown: still under a steady noise, whatever its peaks; up quickly, down slowly */
static void testMeter(void)
{
	AudioMeter m = { 0, 0 };
	unsigned char buf[240];
	unsigned seed = 1;
	int i, k, level = 0, low = 100, high = 0;

	memset(buf, 128, sizeof(buf));
	CHECK_INT(audio_meter_follow(&m, buf, sizeof(buf)), 0);
	for (k = 0; k < 100; k++) {
		/* every other 30 ms twice as loud */
		for (i = 0; i < (int)sizeof(buf); i++) {
			seed = seed * 1103515245u + 12345u;
			buf[i] = (unsigned char)(128 + ((int)(seed >> 16 & 63) - 32) * (k % 2 + 1));
		}
		level = audio_meter_follow(&m, buf, sizeof(buf));
		if (k > 30) {
			low = level < low ? level : low;
			high = level > high ? level : high;
		}
	}
	CHECK(low > 50 && high < 100 && high - low <= 8);
	memset(buf, 128, sizeof(buf));
	CHECK(audio_meter_follow(&m, buf, sizeof(buf)) >= level - 5);
	for (k = 0; k < 300; k++)
		level = audio_meter_follow(&m, buf, sizeof(buf));
	CHECK_INT(level, 0);
	memset(buf, 255, sizeof(buf));
	for (k = 0; k < 10; k++)
		level = audio_meter_follow(&m, buf, sizeof(buf));
	CHECK_INT(level, 100);
}

static void testAscii(void)
{
	char b[32];

	audio_ascii(b, sizeof(b), "\xc3\x81udio \xc3\xa7\xc3\xa3o");
	CHECK(strcmp(b, "Audio cao") == 0);
	audio_ascii(b, sizeof(b), "\xe2\x99\xab x");
	CHECK(strcmp(b, "? x") == 0);
	audio_ascii(b, 4, "abcdef");
	CHECK(strcmp(b, "abc") == 0);
}

static int bright(const Canvas *cv, int x0, int y0, int x1, int y1)
{
	int x, y, n = 0;

	for (y = y0; y < y1; y++)
		for (x = x0; x < x1; x++)
			if ((canvas_get(cv, x, y) & 0xff) >= 0x90)
				n++;
	return n;
}

/* what the mixer shows changes on these; the pactl runs of a reading are clients and do not */
static void testEventShown(void)
{
	CHECK(audio_event_shown("Event 'change' on sink #53"));
	CHECK(audio_event_shown("Event 'new' on sink-input #120"));
	CHECK(audio_event_shown("Event 'remove' on source-output #7\r"));
	CHECK(audio_event_shown("Event 'change' on card #2"));
	CHECK(audio_event_shown("Event 'change' on server #4294967295"));
	CHECK(audio_event_shown("Event 'change' on source #1"));
	CHECK(!audio_event_shown("Event 'new' on client #881"));
	CHECK(!audio_event_shown("Event 'remove' on client #881"));
	CHECK(!audio_event_shown("Event 'change' on client #880"));
	CHECK(!audio_event_shown("Event 'new' on module #31"));
	CHECK(!audio_event_shown("Event 'change' on sink-inputs #1"));
	CHECK(!audio_event_shown(""));
	CHECK(!audio_event_shown(NULL));
}

static void testPictures(void)
{
	static AudioState s;
	static AudioHits hits;
	static AudioWave wave;
	Canvas *tile = canvas_create(56, 56), *win;
	const AudioHit *h;
	int i, found = 0;

	audio_parse(&s, info, sinks, sources, playing, recording);
	/* the default output is muted: MUTE in red in the display */
	audioface_tile(tile, &s);
	CHECK(bright(tile, 2, 37, 54, 54) == 0);
	for (i = 0; i < 56 * 20; i++)
		if (canvas_get(tile, i % 56, 36 + i / 56) == 0xffff5040u)
			found++;
	CHECK(found > 20);
	s.sinks[1].mute = 0;
	audioface_tile(tile, &s);
	CHECK(bright(tile, 2, 37, 54, 54) > 20);	/* 100% */

	win = canvas_create(AUDIO_WINDOW_WIDTH, audioface_height(&s));
	audioface_window(win, &s, &wave, WAVE_SPECTRUM, &hits);
	CHECK(hits.n > 10);
	/* every bar, mute box and dot can be found again where it was drawn */
	for (i = 0; i < hits.n; i++) {
		h = audioface_hit(&hits, hits.hit[i].x + hits.hit[i].w / 2, hits.hit[i].y + hits.hit[i].h / 2);
		CHECK(h == &hits.hit[i]);
	}
	/* the first output's bar: its right end is its loudest */
	for (i = 0; i < hits.n; i++)
		if (hits.hit[i].kind == AUDIO_HIT_VOLUME && !hits.hit[i].stream && hits.hit[i].dir == AUDIO_OUTPUT &&
		    hits.hit[i].item == 0)
			break;
	CHECK(i < hits.n);
	/* every program can be moved: two outputs, two inputs */
	found = 0;
	for (i = 0; i < hits.n; i++)
		found += hits.hit[i].kind == AUDIO_HIT_MOVE;
	CHECK_INT(found, 3);
	CHECK(audioface_hit(&hits, 2, 2) == NULL);
	canvas_destroy(win);
	canvas_destroy(tile);
}

/* the mute box of the first output: as wide as the layout's scale makes it */
static double muteWidth(const AudioState *s, unsigned w, unsigned h)
{
	static AudioHits hits;
	static AudioWave wave;
	Canvas *cv = canvas_create(w, h);
	double width = 0;
	int i;

	audioface_window(cv, s, &wave, WAVE_SPECTRUM, &hits);
	for (i = 0; i < hits.n && width == 0; i++)
		if (hits.hit[i].kind == AUDIO_HIT_MUTE)
			width = hits.hit[i].w;
	canvas_destroy(cv);
	return width;
}

/* a taller window has larger text and controls, not only more space between the rows */
static void testGrows(void)
{
	static AudioState s;
	unsigned h;
	double base;

	audio_parse(&s, info, sinks, sources, playing, recording);
	h = audioface_height(&s);
	base = muteWidth(&s, AUDIO_WINDOW_WIDTH, h);
	CHECK(base > 15.9 && base < 16.1);
	CHECK(muteWidth(&s, AUDIO_WINDOW_WIDTH, h * 2) > base * 1.4);
	CHECK(muteWidth(&s, AUDIO_WINDOW_WIDTH * 2, h * 2) > base * 1.9);
}

/* the zoom is the text's: the graph keeps about its share of the window */
static void testZoomKeepsGraph(void)
{
	static const unsigned sizes[][2] = { { 615, 1045 }, { AUDIO_WINDOW_WIDTH, 812 }, { 1366, 768 } };
	static AudioState s;
	static AudioHits hits;
	static AudioWave wave;
	size_t i;
	int j;

	audio_parse(&s, info, sinks, sources, playing, recording);
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		Canvas *cv = canvas_create(sizes[i][0], sizes[i][1]);
		double zooms[4] = { 1, 0.5, 0.75, 0 }, x, y, w, h[4];

		zooms[3] = audioface_max_zoom(&s, sizes[i][0], sizes[i][1]);
		for (j = 0; j < 4; j++) {
			cv->zoom = zooms[j];
			audioface_window(cv, &s, &wave, WAVE_SPECTRUM, &hits);
			CHECK(audioface_wave_rect(&x, &y, &w, &h[j]));
			CHECK(h[j] < 0.42 * sizes[i][1] && h[j] > 0.07 * sizes[i][1]);
			CHECK(h[j] < h[0] * 1.1 && h[j] > h[0] * 0.4);
		}
		canvas_destroy(cv);
	}
}

/* the sound drawn: a tone lights its band, silence brings all of it down and then nothing moves */
static void testWave(void)
{
	static AudioWave w;
	static short tone[AUDIO_WAVE_RATE / 10];
	const int n = AUDIO_WAVE_RATE / 10;
	Canvas *cv = canvas_create(300, 100);
	int i, best = 0, style, frames = 0;

	for (i = 0; i < n; i++)
		tone[i] = (short)(16000 * sin(2 * 3.14159265358979 * 1000 * i / AUDIO_WAVE_RATE));
	for (i = 0; i < 10; i++) {
		audiowave_feed(&w, tone, (size_t)n);
		CHECK(audiowave_step(&w, 0.1));
	}
	for (i = 0; i < WAVE_BANDS; i++)
		if (w.band[i] > w.band[best])
			best = i;
	/* 1000 Hz from 50 to 11000: 0.555 of the way */
	CHECK(best >= 34 && best <= 36);
	CHECK(w.band[best] > 0.8 && w.band[5] < 0.2 && w.band[WAVE_BANDS - 1] < 0.2);
	for (style = 0; style < WAVE_COUNT; style++) {
		CHECK(audiowave_by_key(audiowave_key((WaveStyle)style)) == (WaveStyle)style);
		canvas_clear(cv, 0xff000000u);
		audiowave_draw(cv, &w, (WaveStyle)style, 10, 10, 280, 80, 1, 0);
		CHECK(bright(cv, 10, 10, 290, 90) > 50);
		/* nothing out of its rectangle */
		CHECK(bright(cv, 0, 0, 300, 10) == 0 && bright(cv, 0, 90, 300, 100) == 0);
		CHECK(bright(cv, 0, 0, 10, 100) == 0 && bright(cv, 290, 0, 300, 100) == 0);
	}
	CHECK(audiowave_by_key(NULL) == WAVE_SPECTRUM && audiowave_by_key("nope") == WAVE_SPECTRUM);
	do
		audiowave_silence(&w, AUDIO_WAVE_RATE / 30);
	while (audiowave_step(&w, 1 / 30.0) && ++frames < 1000);
	CHECK(frames > 30 && frames < 300);
	CHECK(w.band[best] == 0 && w.peak[best] == 0);
	audiowave_feed(&w, tone, (size_t)n);
	CHECK(audiowave_step(&w, 0.1));
	canvas_destroy(cv);
}

/* Ctrl + up to its largest: the text larger, every row and control still in the window (never scrolled) */
static void testZoomFits(void)
{
	static AudioState s;
	static AudioHits hits;
	static AudioWave wave;
	static const unsigned sizes[][2] = { { AUDIO_WINDOW_WIDTH, 0 }, { AUDIO_WINDOW_WIDTH, 812 }, { 600, 1400 }, { 1366, 768 }, { 3840, 2160 } };
	size_t i;
	int j;

	audio_parse(&s, info, sinks, sources, playing, recording);
	for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		unsigned w = sizes[i][0], h = sizes[i][1] ? sizes[i][1] : audioface_height(&s);
		double max = audioface_max_zoom(&s, w, h);
		Canvas *cv = canvas_create(w, h);

		CHECK(max >= 1.0);
		cv->zoom = max;
		audioface_window(cv, &s, &wave, WAVE_SPECTRUM, &hits);
		CHECK(hits.n > 10);
		for (j = 0; j < hits.n; j++)
			CHECK(hits.hit[j].x >= 0 && hits.hit[j].x + hits.hit[j].w <= w + 0.5 &&
			      hits.hit[j].y >= 0 && hits.hit[j].y + hits.hit[j].h <= h + 0.5);
		canvas_destroy(cv);
	}
}

#ifdef __FreeBSD__
/* FreeBSD without a sound server: the pcm devices and their mixers (OSS), one default of each kind */
static void testOss(void)
{
	static AudioState s;
	int i, defaults = 0;

	if (!audio_read(&s, 1))
		return;	/* no sound card, or pactl (PulseAudio) answers instead */
	CHECK(s.nsinks + s.nsources > 0 && s.nplays == 0 && s.nrecs == 0);
	for (i = 0; i < s.nsinks; i++) {
		CHECK(s.sinks[i].volume >= 0 && s.sinks[i].volume <= 100);
		CHECK(s.sinks[i].balance >= -100 && s.sinks[i].balance <= 100);
		defaults += s.sinks[i].isDefault;
	}
	CHECK(defaults <= 1);
	CHECK(defaults == 0 || audio_default(&s, AUDIO_OUTPUT) != NULL);
	CHECK(audio_read_cards(&s) && s.ncards == 0);
}
#endif

int main(void)
{
	RUN(testParse);
	RUN(testCards);
	RUN(testBalanceAndLevel);
	RUN(testMeter);
	RUN(testAscii);
	RUN(testEventShown);
	RUN(testPictures);
	RUN(testZoomFits);
	RUN(testGrows);
	RUN(testZoomKeepsGraph);
	RUN(testWave);
#ifdef __FreeBSD__
	RUN(testOss);
#endif
	return testsDone();
}
