/*
 * record.h -- the screen recorded to a file (ffmpeg, else YUV4MPEG2)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMSHOT_RECORD_H
#define WMSHOT_RECORD_H

#include <wraster.h>

typedef struct ShotRecorder ShotRecorder;

/* path "-": y4m on the standard output; seconds 0: until stopped */
ShotRecorder *shot_recorder_open(const char *path, int width, int height, int fps, double seconds,
				 const char **error);
/* one frame (the sink of shot_record_*): 0 once the recording is over */
int shot_recorder_frame(RImage *img, void *recorder);
/* the file completed: 0 when nothing was recorded or it could not be written */
int shot_recorder_close(ShotRecorder *r);

#endif
