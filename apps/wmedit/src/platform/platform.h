/* What a platform gives the editor: the files and the directories, the
 * commands run, the threads.  posix/ is POSIX. */
#ifndef PLATFORM_H
#define PLATFORM_H

#include <stddef.h>

typedef unsigned long pos_t;
#define POS_NONE	((pos_t)-1)
typedef long rune;	/* a Unicode code point */

/* the files: a handle, -1 when it fails.  write: 1 to write it, 0 to
 * read it, FILE_SCAN to read it for a search (on any thread): a regular
 * file only, opened without waiting (a pipe, a device: -1) */
#define FILE_SCAN	2
int file_open(const char *name, int write);
int file_read(int h, char *buf, int n);
int file_write(int h, const char *buf, int n);
int file_close(int h);		/* 0, or -1 when the data was not written */
int file_kind(const char *name);	/* 0 none, 1 file, 2 directory */
extern const int file_crlf;		/* the newline of a new file */
/* A large file is mapped, not read: the size of an open one (POS_NONE
 * if unknown), all of it mapped read-only (0 if it cannot be).  The bytes
 * stay as they were while mapped: a save writes a new file and renames it
 * over the old one, never into a mapped one.  snapshot: the text of a
 * document, kept from what another program writes into the file (a copy
 * that shares its blocks, where the file system makes one); 0: only read
 * a while (a preview). */
pos_t file_size(int h);
char *file_map(int h, pos_t size, int snapshot);
void file_unmap(char *p, pos_t size);
/* Another program may change a file: what it is now (its identity, size
 * and time; 0 if none), to see that it changed.  One that cuts a mapped
 * file makes its lost bytes read as zeros: file_lost says it happened
 * (once) instead of the editor being killed. */
pos_t file_stamp(const char *name);
/* what git's index keeps of a file, to see whether it changed (the file
 * itself, a link not followed): 0 if there is none */
struct file_stat {
	pos_t size;
	unsigned long mtime, mtime_ns;
	int kind;		/* 1 file, 2 folder, 3 link, 4 another kind */
	int exec;		/* a file the owner can run */
};
int file_stat(const char *name, struct file_stat *st);
int file_lost(void);
void file_idle(void);	/* now and then: a file mapped made safe from others */

/* the directories: the entries of one, a name and whether it is one */
int dir_open(const char *path);
int dir_next(char *name, int max, int *isdir);	/* 0 at the end */
void dir_close(void);
/* the next entry, for a walk of a tree: its kind (0 at the end).  A link
 * to a file is a file; a link to a folder is DK_OTHER (not followed: a
 * walk cannot loop) */
enum { DK_END, DK_FILE, DK_DIR, DK_OTHER };
int dir_entry(char *name, int max);
/* the file of the settings (its folder made): 0 if there is none */
int plat_config(char *buf, int max);
/* sh -c cmd in dir (0: here), the n bytes of in as its input: its status
 * (-1 not run, -2 stopped, too long), what it wrote to *out and to *err
 * (each freed with free) */
int plat_run(const char *cmd, const char *dir, const char *in, size_t n,
    char **out, size_t *outn, char **err, size_t *errn);
void plat_cwd(char *buf, int max);	/* the current directory, ended
					   by its separator */
int plat_chdir(const char *path);	/* it made the current one: 0 if not */
/* a new folder: 0, or why it was not made */
const char *dir_make(const char *path);
/* a file or a folder moved to the Trash of the desktop (the freedesktop.org
 * Trash: the one the file managers show, and restore from): 0, or why it
 * was not moved */
const char *plat_trash(const char *path);
/* a file or a folder (all that is in it) copied to to, a name that is
 * free; a link copied as a link: 0, or why not (what was made of to is
 * taken away) */
const char *plat_copy(const char *from, const char *to);
/* moved (or renamed) to to, a name that is free; to another file system,
 * copied and then removed: 0, or why not */
const char *plat_move(const char *from, const char *to);
/* a file, or a folder and all that is in it, deleted for good (not to the
 * Trash; a link: the link, not what it points to): 0, or why not all of it */
const char *plat_delete(const char *path);
/* what File > Explorer > Properties shows of a file or a folder */
struct file_info {
	int kind;		/* 1 file, 2 folder, 3 another kind (a device ...) */
	int link;		/* a symbolic link: the rest is of what it points to */
	pos_t size;
	char mode[12];		/* as ls has it: drwxr-xr-x */
	char owner[40];		/* user:group */
	char modified[32];	/* 2026-11-12 10:30:00, local time */
	char target[1024];	/* of a link */
};
int file_info(const char *path, struct file_info *fi);	/* 0 if none */
/* what is in a folder, all the way down (links not followed): 0 when it
 * stopped after ms milliseconds, the counts so far */
int dir_usage(const char *path, pos_t *files, pos_t *dirs, pos_t *bytes, int ms);
extern const char path_sep;		/* '/' or '\\' */
/* the drives (bit 0 is A:), when the root has a parent: the list of them */
unsigned plat_drives(void);

extern const char plat_encoding[];	/* "UTF-8" */
/* n in decimal at s: its length */
int udec(char *s, pos_t n);


/* threads: the search of a project's text, on each core.  A lock is
 * also where threads wait for each other (a monitor). */
struct plat_thread;
struct plat_lock;
int plat_cpus(void);		/* the cores, at least 1 */
long plat_ms(void);		/* a clock in milliseconds, of the wall, steady */
/* fn(arg) on a thread of its own: 0 if it cannot be made */
struct plat_thread *plat_thread_start(void (*fn)(void *), void *arg);
void plat_thread_join(struct plat_thread *t);	/* its end waited for */
struct plat_lock *plat_lock_new(void);	/* 0 without memory */
void plat_lock_free(struct plat_lock *l);
void plat_lock(struct plat_lock *l);
void plat_unlock(struct plat_lock *l);
/* the lock held: let go until plat_wake, or ms milliseconds (ms < 0: no
 * limit), and held again */
void plat_wait(struct plat_lock *l, int ms);
void plat_wake(struct plat_lock *l);	/* each thread waiting */

/* the name of the program: wmed (the console) or wmedit (the window) */
extern const char plat_name[];
/* the options of the mode alone, in --help: pairs of the flags and their
 * help (in English, translated where printed); 0 ends them */
extern const char *const plat_options[];

/* a message out of the editor (--help, an error before the screen) */
void plat_print(const char *s);

#endif
