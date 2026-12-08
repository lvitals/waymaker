/*
 * editor.h -- the window where a screenshot is drawn on, saved, copied (swappy's)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WMSHOT_EDITOR_H
#define WMSHOT_EDITOR_H

#include <WINGs/WINGs.h>
#include "paint.h"

/* $XDG_CONFIG_HOME/waymaker/WMShot, a property list as Waymaker's own */
enum { SHOT_CARET_BAR, SHOT_CARET_UNDERLINE, SHOT_CARET_BLOCK };

typedef struct ShotConfig {
	char *saveDirectory;	/* SaveDirectory: ~ and $VARS expanded */
	char *fileNameFormat;	/* FileNameFormat: strftime(3) */
	int lineSize;	/* LineSize: 1-50 */
	int textSize;	/* TextSize: 10-50 */
	PaintTool paintMode;	/* PaintMode: brush, text, rectangle, ellipse, arrow, line, blur, crop,
				   highlighter, step, pixelate, select */
	int earlyExit;	/* EarlyExit: quit once saved or copied */
	int fillShape;	/* FillShape */
	int autoSave;	/* AutoSave: saved on quitting */
	uint32_t customColor;	/* CustomColor: "#rrggbb" */
	int transparent;	/* Transparent */
	int transparency;	/* Transparency: 5-95, percent see-through */
	int captureCursor;	/* CaptureCursor */
	int notify;	/* Notify: a notification once saved */
	char *textFont;	/* TextFont: a font's name ("Serif:bold"); NULL: the bold system font */
	int textOutline;	/* TextOutline: texts with a contrasting edge */
	int showPanel;	/* ShowPanel: the rows of buttons (Ctrl+B, --no-decorations) */
	char *format;	/* ImageFormat: png, jpeg, ppm (-t); NULL: from the file's name, else png */
	int quality;	/* JpegQuality: 1-100 (-q) */
	char *shareCommand;	/* ShareCommand: run with the file saved (%f) */
	char *ocrLanguages;	/* OcrLanguages: tesseract's -l ("eng+por"); NULL: its own */
	int caretBlink;	/* CaretBlink: the caret of a text being typed blinks */
	int caretBlinkTime;	/* CaretBlinkTime: 200-1500 ms, each half of a blink */
	int caretShape;	/* CaretShape: bar, underline, block (SHOT_CARET_*) */
} ShotConfig;

void shot_config_load(ShotConfig *cfg);
/* the file of a new screenshot in SaveDirectory (made when missing): new string */
char *shot_config_new_path(const ShotConfig *cfg);

/* "png", "jpeg" or "ppm": the format asked (-t, ImageFormat), else the file's extension, else png */
const char *shot_format_of(const ShotConfig *cfg, const char *path);
/* "png", "jpeg", "ppm" for -t's word (jpg too); NULL: none of them */
const char *shot_format_named(const char *name);
/* writes img to path ("-": standard output) in its format; False and *error on failure */
int shot_save_image(RImage *img, const char *path, const ShotConfig *cfg, const char **error);
/* the image on the clipboard as PNG (kept by Waymaker, else by wmclip when there is one, else
 * owned by view while wmshot runs); 2: owned */
int shot_copy_png(RImage *img, WMView *owner, const char **error);
/* the same with any bytes of a type ("text/plain;charset=utf-8") */
int shot_copy_data(const unsigned char *data, size_t size, const char *mime, WMView *owner, const char **error);
/* the picture as a PNG in the session's runtime directory: its path (new), the file the caller's */
char *shot_temporary_png(RImage *img);
/* tesseract is installed */
int shot_can_read_text(void);
/* the text tesseract reads in the picture: new string; NULL and *error when none */
char *shot_read_text(RImage *img, const ShotConfig *cfg, const char **error);
/* ShareCommand run with the file */
int shot_share(const ShotConfig *cfg, const char *path, const char **error);
/* "Screenshot saved" with the file, through org.freedesktop.Notifications; its buttons
 * (Open, Edit, Show in Folder) answered by a process of its own */
void shot_notify_saved(const char *path, RImage *thumbnail);
/* the program the Edit button runs (argv[0] when it has a path) */
void shot_set_program(const char *argv0);

typedef struct ShotEditorOptions {
	double scale;	/* pixels of the image per logical pixel (HiDPI captures) */
	const char *outputFile;	/* -o: where Save writes; NULL: a new file in SaveDirectory */
	const char *title;	/* the window's title; NULL: Screenshot */
	int printPath;	/* the file saved printed on the standard output (the portal reads it) */
} ShotEditorOptions;

/* opens the editor on img (taken) in scr; returns when the window is open: the loop runs it */
void shot_editor_open(WMScreen *scr, RImage *img, const ShotConfig *cfg, const ShotEditorOptions *opt);
/* a window of the picture alone kept over the others (--pin); returns when it is open */
void shot_pin_open(WMScreen *scr, RImage *img, double scale);
/* a pinned window of the picture, in a process of its own (the editor's Pin) */
int shot_pin_apart(RImage *img, const char **error);

/* the editor drawn once (headless tests): the window as an image, new */
RImage *shot_editor_snapshot(void);
/* runs a key, as typed (tests): its keysym and its text */
void shot_editor_key(unsigned keysym, const char *text, unsigned state);
/* a drag on the image from (x0, y0) to (x1, y1), in pixels of the image (tests) */
void shot_editor_drag(PaintTool tool, double x0, double y0, double x1, double y1);
/* the size typed over its number, then Return unless open (tests) */
void shot_editor_type_size(const char *text, int open);
/* the size of the line or the text now (tests) */
int shot_editor_size(void);
/* the wheel over the image at (x, y), pixels of the image, with the modifiers (tests) */
void shot_editor_wheel(int up, double x, double y, unsigned state);

#endif
