/*
 * audioface.h -- the pictures of wayaudio, as wayclock's
 *
 * The tile: the default output's and input's volume as bars beside a
 * speaker and a microphone, the output's in large digits ("MUTE" when it
 * is muted). The window, a mixer: every output and input (the default one
 * marked: a click on the mark makes another the default), its mute and
 * volume; every program playing or recording, its volume, mute and the
 * device it goes to (a click moves it to the next one). Below them the
 * sound being played, as one of the graphs of audiowave.h, with arrows to
 * the one before and the one after.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_AUDIOFACE_H
#define WAYMAKER_APPS_AUDIOFACE_H

#include "audiowave.h"

#include <WINGs/WAudio.h>
#include <WINGs/WCanvas.h>

#define AUDIO_WINDOW_WIDTH 580
#define AUDIO_MAX_HITS 256

typedef enum {
	AUDIO_HIT_NONE,
	AUDIO_HIT_DEFAULT,	/* makes the device the default */
	AUDIO_HIT_MUTE,
	AUDIO_HIT_VOLUME,	/* the bar: the volume where it was clicked */
	AUDIO_HIT_MOVE,	/* a program to the next device */
	AUDIO_HIT_WAVE_PREV,	/* the graph of the sound: the one before */
	AUDIO_HIT_WAVE_NEXT,
	AUDIO_HIT_WAVE	/* its panel: the wheel changes it */
} AudioHitKind;

typedef struct {
	AudioHitKind kind;
	AudioKind dir;	/* output or input */
	int stream;	/* a program (else a device) */
	int item;	/* its index in the AudioState's list */
	double x, y, w, h;
} AudioHit;

typedef struct {
	AudioHit hit[AUDIO_MAX_HITS];
	int n;
} AudioHits;

/* the bar's range: 0 to 100%, louder only with the wheel */
#define AUDIO_BAR_MAX 100

void audioface_tile(Canvas *cv, const AudioState *s);
unsigned audioface_height(const AudioState *s);
/* the largest zoom of its content in a window of full_w x full_h (1 or more): the text no
 * larger than the rows, as short as they can be, and the width hold it */
double audioface_max_zoom(const AudioState *s, double full_w, double full_h);
/* draws the mixer and where its clicks go */
void audioface_window(Canvas *cv, const AudioState *s, const AudioWave *wave, WaveStyle style, AudioHits *hits);
/* the graph alone, over the window as audioface_window last drew it, and where it is there (0: no room for it) */
void audioface_wave(Canvas *cv, const AudioState *s, const AudioWave *wave, WaveStyle style);
int audioface_wave_rect(double *x, double *y, double *w, double *h);
/* what is at (x, y); NULL: nothing */
const AudioHit *audioface_hit(const AudioHits *hits, double x, double y);

#endif
