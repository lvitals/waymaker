/*
 * audiowave.h -- the sound being played, drawn: the graphs of wayaudio's mixer
 *
 * The samples of the output go in (audiowave_feed), a step every frame
 * (audiowave_step) makes the levels of the bands of frequencies follow them,
 * and one of the graphs is drawn: the spectrum in blocks with its peaks, the
 * line of an oscilloscope, the wave of the last seconds going by, the
 * spectrum mirrored around its middle, the spectrum as a curve.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WAYMAKER_APPS_AUDIOWAVE_H
#define WAYMAKER_APPS_AUDIOWAVE_H

#include <WINGs/WCanvas.h>

#include <stddef.h>

#define WAVE_SAMPLES 2048	/* those a spectrum is made of: a power of two */
#define WAVE_BANDS 64
#define WAVE_HISTORY 256	/* the wave going by: blocks of WAVE_BLOCK samples */
#define WAVE_BLOCK 480	/* 20 ms */

typedef enum {
	WAVE_SPECTRUM,
	WAVE_SCOPE,
	WAVE_FLOW,
	WAVE_MIRROR,
	WAVE_CURVE,
	WAVE_COUNT
} WaveStyle;

/* starts zeroed: silence */
typedef struct {
	float ring[WAVE_SAMPLES];	/* the last samples, -1 to 1; the oldest at pos */
	int pos;
	double band[WAVE_BANDS], peak[WAVE_BANDS];	/* 0 to 1 */
	double hold[WAVE_BANDS];	/* seconds a peak still stays */
	float history[WAVE_HISTORY];	/* the loudest of each block, 0 to 1; the oldest at hpos */
	int hpos;
	float blockPeak;
	int blockLen;
	size_t quiet;	/* samples since the last one that is heard */
	int still;	/* nothing moves: not drawn */
} AudioWave;

void audiowave_feed(AudioWave *w, const short *samples, size_t n);
/* n samples of silence: nothing came */
void audiowave_silence(AudioWave *w, size_t n);
/* dt seconds later; 0 when the graphs are as they were (silence, all of it gone by): no need to draw */
int audiowave_step(AudioWave *w, double dt);

const char *audiowave_key(WaveStyle style);	/* the name kept: "Spectrum" */
const char *audiowave_title(WaveStyle style);	/* N_(), in capitals */
WaveStyle audiowave_by_key(const char *key);	/* the first when unknown */

/* a graph in the rectangle, over its background; k: the scale of the layout; muted: in red, dim */
void audiowave_draw(Canvas *cv, const AudioWave *w, WaveStyle style, double x, double y, double width, double height,
		    double k, int muted);

#endif
