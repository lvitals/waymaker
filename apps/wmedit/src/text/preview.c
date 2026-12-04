/* The preview of a file: read as the editor would open it (a large one
 * mapped), told binary by a zero byte at its start, its language known;
 * kept while it is the one shown (project.h). */
#include <string.h>
#include "project.h"

static struct buf pv;
static char pv_inited;
static char pv_path[PATH_MAX_];	/* its file: "" none */
static int pv_kind = PV_NONE;
static int pv_lang;

/* the file at path read for the preview (once: kept while it is the
 * one shown) */
int
preview_load(const char *path)
{
	struct buf *keep = B;
	pos_t i, n;
	size_t k = strlen(path);

	if(pv_path[0] && strcmp(path, pv_path) == 0)
		return pv_kind;
	if(k >= sizeof pv_path)
		k = sizeof pv_path - 1;
	memcpy(pv_path, path, k);
	pv_path[k] = 0;
	B = &pv;
	if(!pv_inited) {
		buf_init();
		pv_inited = 1;
	}
	pv_kind = PV_UNREAD;
	if(buf_load_search(path) == B_OK) {	/* large: mapped, never copied */
		pv_kind = PV_TEXT;
		n = buf_len() < 8192 ? buf_len() : 8192;
		for(i = 0; i < n; i++)
			if(BCH(i) == 0) {
				pv_kind = PV_BINARY;
				break;
			}
		pv_lang = lang_detect(path);
	}
	if(pv_kind != PV_TEXT)
		buf_free();
	B = keep;
	return pv_kind;
}

void
preview_forget(void)
{
	struct buf *keep = B;

	if(pv_inited && pv_path[0]) {
		B = &pv;
		buf_free();
		B = keep;
	}
	pv_path[0] = 0;
}

struct buf *
preview_buf(void)
{
	return &pv;
}

int
preview_lang(void)
{
	return pv_lang;
}

pos_t
preview_first(pos_t line, int h, long *scroll)
{
	struct buf *keep = B;
	pos_t first = line > (pos_t)(h / 2) ? line - (pos_t)(h / 2) : 0;

	B = &pv;
	/* moved by the wheel: not above the first line, nor further down
	   than the last one at the bottom (a line past the last starts where
	   the last does: buf_lineoff) */
	if(*scroll < 0 && (pos_t)-*scroll > first)
		*scroll = -(long)first;
	first += (pos_t)*scroll;
	while(*scroll > 0 && h > 1 &&
	    buf_lineoff(first + (pos_t)h - 1) == buf_lineoff(first + (pos_t)h - 2)) {
		first--;
		(*scroll)--;
	}
	B = keep;
	return first;
}
