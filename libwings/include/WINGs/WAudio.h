/*
 * WAudio.h -- the sound of the system, for wayaudio and WPrefs
 *
 * The outputs (sinks) and inputs (sources) with their volume, balance and
 * mute, the default of each, the programs playing (sink inputs) and
 * recording (source outputs) with theirs, and the sound cards with their
 * profiles (what a card is used as: stereo out, HDMI, duplex...). Read from
 * and changed through pactl, the client of PulseAudio that also speaks to
 * PipeWire: no library to link, its JSON output (pactl -f json) read here;
 * it runs without a shell, the device names passed as arguments. The level
 * of an input is read from parec's samples.
 *
 * The texts (descriptions, names of programs) are UTF-8 as the server
 * gives them; audio_ascii() for a font without accents.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _WAUDIO_H_
#define _WAUDIO_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>

#define AUDIO_MAX_DEVICES 16
#define AUDIO_MAX_STREAMS 32
#define AUDIO_MAX_CARDS 8
#define AUDIO_MAX_PROFILES 24

typedef struct {
	int index;
	char name[160];	/* pactl's name of it */
	char desc[160];	/* what to call it */
	int volume;	/* % of the loudest channel; above 100 when boosted */
	int balance;	/* -100 all left ... 100 all right */
	int mute;
	int isDefault;
	char channelMap[128];	/* "front-left,front-right" */
	int card;	/* the id of its card (AudioCard.id), -1: none */
} AudioDevice;

typedef struct {
	int index;
	char app[64];	/* the program */
	char media[96];	/* what it plays or records */
	char icon[64];	/* the program's icon name, "" when none */
	char binary[64];	/* the program's file (application.process.binary), "" when unknown */
	char role[24];	/* media.role: video, music, game, event, phone, test...; "" when not said */
	char file[256];	/* media.filename: the file it plays, "" when none */
	char speaker[32];	/* waymaker.speaker: a test of one speaker ("front-left"), "" for any other */
	int volume, mute;
	int device;	/* the index of the sink or source it goes to */
} AudioStream;

typedef struct {
	char name[96];	/* pactl's name ("output:analog-stereo") */
	char desc[128];
	int available;
	int sinks, sources;	/* the outputs and inputs it gives */
} AudioProfile;

typedef struct {
	int id;	/* the server's object id, AudioDevice.card */
	char name[160];
	char desc[128];
	char active[96];	/* the profile in use */
	AudioProfile profiles[AUDIO_MAX_PROFILES];
	int nprofiles;
} AudioCard;

typedef struct {
	AudioDevice sinks[AUDIO_MAX_DEVICES], sources[AUDIO_MAX_DEVICES];
	int nsinks, nsources;
	AudioStream plays[AUDIO_MAX_STREAMS], recs[AUDIO_MAX_STREAMS];
	int nplays, nrecs;
	AudioCard cards[AUDIO_MAX_CARDS];
	int ncards;
	char defSink[160], defSource[160];
	int ok;	/* the sound server answered */
} AudioState;

typedef enum { AUDIO_OUTPUT, AUDIO_INPUT } AudioKind;

/*
 * From the JSON of pactl info, list sinks, list sources, list sink-inputs
 * and list source-outputs (any NULL: that part empty). The monitors of the
 * outputs are not inputs.
 */
void audio_parse(AudioState *s, const char *info, const char *sinks, const char *sources, const char *playing,
		 const char *recording);
/* from the JSON of pactl list cards (NULL: none) */
void audio_parse_cards(AudioState *s, const char *cards);

/* reads it all; streams: the programs too. 0 when pactl does not answer */
int audio_read(AudioState *s, int streams);
/* the cards and their profiles (after audio_read); 0 when pactl does not answer */
int audio_read_cards(AudioState *s);

/* the default output or input, NULL: none */
const AudioDevice *audio_default(const AudioState *s, AudioKind kind);
/* the card of a device, NULL: none (or not read) */
const AudioCard *audio_card_of(const AudioState *s, const AudioDevice *d);
/* the profile of a card by its name, -1: none */
int audio_profile_index(const AudioCard *c, const char *name);

/* changes: 0 when pactl failed */
int audio_set_volume(AudioKind kind, const char *name, int percent);
int audio_toggle_mute(AudioKind kind, const char *name);
int audio_set_mute(AudioKind kind, const char *name, int mute);
int audio_set_default(AudioKind kind, const char *name);
int audio_set_stream_volume(AudioKind kind, int index, int percent);
int audio_toggle_stream_mute(AudioKind kind, int index);
int audio_move_stream(AudioKind kind, int index, int deviceIndex);
int audio_set_profile(const char *card, const char *profile);
/*
 * The volume of each channel for percent and a balance (-100 ... 100): the
 * channels of the quieter side lowered, as a mixer's balance does; those of
 * neither side (center, LFE, mono) at percent. In out, "50%" per channel,
 * as many as the map has; their count back.
 */
int audio_channel_volumes(const char *channelMap, int percent, int balance, char out[][12], int max);
/* the volume and the balance of a device together (audio_channel_volumes) */
int audio_set_volume_balance(AudioKind kind, const AudioDevice *d, int percent, int balance);

/* the text of UTF-8 in ASCII: accents dropped, others '?' */
void audio_ascii(char *out, size_t size, const char *in);

/*
 * pactl subscribe, to know when something changed: the descriptor to wait on
 * (readable when it wrote, a line an event); -1 when it cannot start.
 * audio_subscribe_read reads what came: 1 when a line of it is about what the
 * mixer shows (audio_event_shown), 0 when none is, -1 when pactl ended (the
 * server went away). audio_subscribe_stop ends it.
 */
int audio_subscribe(void);
int audio_subscribe_read(void);
void audio_subscribe_stop(void);
/*
 * A line of pactl subscribe ("Event 'change' on sink #53") about what the
 * mixer shows: a device, a card, a program playing or recording, the server
 * (its defaults). Not a client coming or going: every pactl run is one, the
 * reading after an event among them.
 */
int audio_event_shown(const char *line);

/*
 * The level of an input: parec records it (8 bit, one channel, 100 times
 * a second, named "Peak detect" so that mixers leave it out); its output
 * to read, -1 when it cannot start. audio_meter_level: the loudest of
 * those samples in percent. audio_meter_stop ends it.
 *
 * audio_meter_follow: the level to show, in percent of a scale of decibels
 * (AUDIO_METER_RANGE of them): the loudness of the samples since the last
 * call evened out in time, so that it follows a voice without trembling.
 * The AudioMeter starts zeroed.
 */
#define AUDIO_METER_RATE 8000	/* samples a second */
#define AUDIO_METER_RANGE 42.0	/* 8 bits hold no less */
typedef struct AudioMeter {
	double power;	/* the mean square, 1: the loudest tone */
	int shown;
} AudioMeter;
int audio_meter_follow(AudioMeter *m, const unsigned char *samples, size_t n);
int audio_meter_start(const char *source);
int audio_meter_level(const unsigned char *samples, size_t n);
void audio_meter_stop(void);
/*
 * What an output plays, to draw it: its monitor recorded by parec as the
 * level of an input is (signed 16 bit of this computer, one channel,
 * AUDIO_WAVE_RATE a second); its output to read, without waiting, -1 when it
 * cannot start (OSS has no monitor). One recording at a time: it ends a
 * meter's, and audio_meter_stop ends it.
 */
#define AUDIO_WAVE_RATE 24000
int audio_wave_start(const char *sink);
/*
 * OSS (FreeBSD without a sound server): audio_uses_oss is true; a test
 * sound played here on one speaker of the output device ("front-left",
 * "front-right", NULL both): the file (through ffmpeg when there is one),
 * else a tone. It returns once played; 0 where it cannot (a sound server:
 * paplay or pw-play play it). The programs read there have no volume of
 * their own: theirs is their device's, changed there.
 */
int audio_uses_oss(void);
int audio_play_test(const char *device, const char *speaker, const char *file);
/*
 * OSS keeps no choice: the output and input audio_set_default last made
 * are kept in the user's state and put back here, at the session's start
 * (virtual_oss starts on the system's device). A sound server keeps them
 * itself: nothing done.
 */
void audio_restore_defaults(void);

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif
