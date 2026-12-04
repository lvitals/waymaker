/* The paths of the platform (its separator: path_sep). */
#ifndef PATH_H
#define PATH_H

#include "../platform/platform.h"

#define PATH_MAX_	1024	/* the longest path, with its 0 */

void path_join(char *out, const char *dir, const char *name);	/* name on dir (out: PATH_MAX_) */
void path_normalize(char *p);	/* . and .. taken out */
const char *path_last(const char *p);	/* the last part: a file's name */
int issep(int c);		/* a separator of the platform */
size_t rootlen(const char *p);	/* the root of p: "/", or "A:\", "A:", "\" */

#endif
