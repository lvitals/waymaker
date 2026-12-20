/*
 * WUtil.h -- general purpose utilities of libwings.
 *
 * Part of Waymaker, derived from the WINGs toolkit of Window Maker.
 * Copyright (c) 1997-2003 Alfredo K. Kojima
 * Copyright (c) 1998-2003 Dan Pascu
 * Copyright (c) 2026 Waymaker contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The API keeps the names and the semantics of the original WUtil.h; it
 * needs only ISO C99 and POSIX.1-2008.
 */
#ifndef _WUTIL_H_
#define _WUTIL_H_

/* the API, and only it, is exported from the library (built with -fvisibility=hidden) */
#if defined(__GNUC__)
#pragma GCC visibility push(default)
#endif

#include <stddef.h>
#include <stdarg.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Basic types                                                        */
/* ------------------------------------------------------------------ */

#ifndef WINGS_BOOL_DEFINED
#define WINGS_BOOL_DEFINED
typedef int Bool;
#endif

#ifndef True
#define True 1
#endif
#ifndef False
#define False 0
#endif

#ifndef WMIN
#define WMIN(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef WMAX
#define WMAX(a, b) ((a) > (b) ? (a) : (b))
#endif

#define WM_NOTFOUND (-1)
#define WM_ANY_ITEM ((void *)-1)

typedef struct {
	int position;
	int count;
} WMRange;

WMRange wmkrange(int start, int count);

typedef int WMCompareDataProc(const void *item1, const void *item2);
typedef void WMFreeDataProc(void *data);
typedef int WMMatchDataProc(const void *item, const void *cdata);
typedef void WMCallback(void *data);

/* ------------------------------------------------------------------ */
/* Memory, strings and messages                                       */
/* ------------------------------------------------------------------ */

void *wmalloc(size_t size);	/* zero filled, aborts on failure */
void *wrealloc(void *ptr, size_t newsize);
void wfree(void *ptr);

/* Reference counted blocks: the block is freed when the count drops to 0. */
void *wretain(void *ptr);
void wrelease(void *ptr);

char *wstrdup(const char *str);
char *wstrndup(const char *str, size_t len);
char *wstrconcat(const char *str1, const char *str2);	/* new string */
char *wstrappend(char *dst, const char *src);	/* reallocates dst */
size_t wstrlcpy(char *dst, const char *src, size_t siz);
size_t wstrlcat(char *dst, const char *src, size_t siz);
char *wtrimspace(const char *s);	/* new string */
char *wshellquote(const char *s);	/* new string, quoted for /bin/sh */
char *wstrprintf(const char *fmt, ...);	/* new string */

/* Splits a command line honouring quotes and backslashes. */
void wtokensplit(char *command, char ***argv, int *argc);
char *wtokenjoin(char **list, int count);
void wtokenfree(char **tokens, int count);

/* UTF-8 helpers (all lengths and offsets in bytes) */
int wutf8_decode(const char *s, size_t len, unsigned int *codepoint);
int wutf8_encode(unsigned int codepoint, char out[4]);
int wutf8_next(const char *s, size_t len);	/* bytes in the char at s */
int wutf8_prev(const char *s, size_t pos);	/* bytes in the char before pos */
/* the same for what a reader takes for one character (a grapheme cluster, Unicode UAX #29): an
 * e and its combining accent, a flag, an emoji joined by ZWJ, a Hangul syllable, an Indic conjunct.
 * s is at a boundary; for the one before pos, pos is */
int wutf8_next_grapheme(const char *s, size_t len);
int wutf8_prev_grapheme(const char *s, size_t pos);
size_t wutf8_length(const char *s);	/* number of code points */
/* the text as valid UTF-8: what is not (a byte of a picture, half a character) as U+FFFD; new string */
char *wutf8_valid(const char *s);

typedef void wmessage_hook(int level, const char *msg);
enum {
	WMESSAGE_INFO,
	WMESSAGE_WARNING,
	WMESSAGE_ERROR,
	WMESSAGE_FATAL
};
/* Installs a hook that receives every message (NULL restores stderr). */
wmessage_hook *wsetmessagehook(wmessage_hook *hook);

void wmessage(const char *msg, ...);
void wwarning(const char *msg, ...);
void werror(const char *msg, ...);
void wsyserror(const char *msg, ...);
void wsyserrorwithcode(int error, const char *msg, ...);
void wfatal(const char *msg, ...);

const char *wgethomedir(void);
char *wexpandpath(const char *path);	/* expands ~ and $VAR */
char *wfindfile(const char *paths, const char *file);	/* ':' separated */
char *wfindfileinlist(char *const *path_list, const char *file);
char *wfindfileinarray(void *paths, const char *file);	/* WMPropList array */
/* a path as a file:// URI, its bytes escaped (RFC 8089): new string */
char *wfileuri(const char *path);
/* the path of a file:// URI (file:///p or file://host/p), %XX decoded: new string; NULL for another scheme */
char *wpathfromfileuri(const char *uri);
/*
 * Configuration and data follow the XDG Base Directory specification:
 *   user config   $XDG_CONFIG_HOME/<subdir>   (default ~/.config/<subdir>)
 *   user data     $XDG_DATA_HOME/<subdir>     (default ~/.local/share/<subdir>)
 *   system config first entry of $XDG_CONFIG_DIRS + /<subdir>
 *                                             (default /etc/xdg/<subdir>)
 * <subdir> is "waymaker" unless changed with wsetconfigsubdir().
 */
void wsetconfigsubdir(const char *name);
const char *wuserconfigpath(void);
const char *wuserdatapath(void);
const char *wsystemconfigpath(void);
char *wdefaultspathfordomain(const char *domain);
char *wglobaldefaultspathfordomain(const char *domain);
Bool wmkdirhier(const char *path);
/*
 * In a child process that goes on without exec: the descriptors of the
 * program let go, but the three standard ones and keep (-1: none). With the
 * connection to the compositor kept there, the program's windows would stay
 * on the screen after it quit, nobody there to answer them.
 */
void wcloseinherited(int keep);
Bool wrmdirhier(const char *path);

void wusleep(unsigned int usec);
long wgetmilliseconds(void);	/* monotonic clock */

/* ------------------------------------------------------------------ */
/* WMArray: dynamic array of pointers                                 */
/* ------------------------------------------------------------------ */

typedef struct W_Array WMArray;
typedef int WMArrayIterator;

WMArray *WMCreateArray(int initialSize);
WMArray *WMCreateArrayWithDestructor(int initialSize, WMFreeDataProc *destructor);
WMArray *WMCreateArrayWithArray(WMArray *array);
#define WMDuplicateArray(array) WMCreateArrayWithArray(array)
void WMEmptyArray(WMArray *array);
void WMFreeArray(WMArray *array);
int WMGetArrayItemCount(WMArray *array);
void WMAppendArray(WMArray *array, WMArray *other);
void WMAddToArray(WMArray *array, void *item);
void WMInsertInArray(WMArray *array, int index, void *item);
void *WMReplaceInArray(WMArray *array, int index, void *item);
int WMDeleteFromArray(WMArray *array, int index);	/* calls destructor */
int WMRemoveFromArrayMatching(WMArray *array, WMMatchDataProc *match, void *cdata);
#define WMRemoveFromArray(array, item) WMRemoveFromArrayMatching(array, NULL, item)
void *WMGetFromArray(WMArray *array, int index);
#define WMGetFirstInArray(array, item) WMFindInArray(array, NULL, item)
void *WMPopFromArray(WMArray *array);	/* no destructor */
int WMFindInArray(WMArray *array, WMMatchDataProc *match, void *cdata);
int WMCountInArray(WMArray *array, void *item);
void WMSortArray(WMArray *array, WMCompareDataProc *comparer);	/* stable */
void WMMapArray(WMArray *array, void (*function)(void *, void *), void *data);
WMArray *WMGetSubarrayWithRange(WMArray *array, WMRange range);
void *WMArrayFirst(WMArray *array, WMArrayIterator *iter);
void *WMArrayLast(WMArray *array, WMArrayIterator *iter);
void *WMArrayNext(WMArray *array, WMArrayIterator *iter);
void *WMArrayPrevious(WMArray *array, WMArrayIterator *iter);

#define WM_ITERATE_ARRAY(array, var, i) \
	for (var = WMArrayFirst(array, &(i)); (i) != WM_NOTFOUND; \
	     var = WMArrayNext(array, &(i)))

/*
 * The folders of the XDG Base Directory specification, the user's first,
 * each with sub after a '/' (sub NULL or "": the folders themselves):
 * WXDGData $XDG_DATA_HOME then $XDG_DATA_DIRS (defaults ~/.local/share,
 * /usr/local/share:/usr/share), WXDGConfig $XDG_CONFIG_HOME then
 * $XDG_CONFIG_DIRS (~/.config, /etc/xdg), WXDGState $XDG_STATE_HOME
 * (~/.local/state: what a program keeps between its runs, the user's
 * only); a value not absolute is ignored. A new array of new strings.
 */
typedef enum { WXDGData, WXDGConfig, WXDGState, WXDGCache } WXDGKind;
WMArray *wxdgsearchpath(WXDGKind kind, const char *sub);
/* the first readable rel in those folders, the user's first: new string, NULL when none */
char *wxdgfindfile(WXDGKind kind, const char *rel);
/* the user's folder of that kind (the first of them), with sub after a '/' when given: new string */
char *wxdguserdir(WXDGKind kind, const char *sub);
#define WM_ETARETI_ARRAY(array, var, i) \
	for (var = WMArrayLast(array, &(i)); (i) != WM_NOTFOUND; \
	     var = WMArrayPrevious(array, &(i)))

/* ------------------------------------------------------------------ */
/* WMHashTable                                                        */
/* ------------------------------------------------------------------ */

typedef struct W_HashTable WMHashTable;

typedef struct {
	unsigned (*hash)(const void *key);
	Bool (*keyIsEqual)(const void *key1, const void *key2);
	void *(*retainKey)(const void *key);
	void (*releaseKey)(const void *key);
} WMHashTableCallbacks;

typedef struct {
	const void *table;
	const void *nextItem;
	int index;
} WMHashEnumerator;

extern const WMHashTableCallbacks WMIntHashCallbacks;	/* keys are ints */
extern const WMHashTableCallbacks WMStringHashCallbacks;	/* copies keys */
extern const WMHashTableCallbacks WMStringPointerHashCallbacks;

WMHashTable *WMCreateHashTable(const WMHashTableCallbacks callbacks);
void WMFreeHashTable(WMHashTable *table);
void WMResetHashTable(WMHashTable *table);
unsigned WMCountHashTable(WMHashTable *table);
void *WMHashGet(WMHashTable *table, const void *key);
Bool WMHashGetItemAndKey(WMHashTable *table, const void *key, void **retItem, void **retKey);
void *WMHashInsert(WMHashTable *table, const void *key, const void *data);
void WMHashRemove(WMHashTable *table, const void *key);
WMHashEnumerator WMEnumerateHashTable(WMHashTable *table);
void *WMNextHashEnumeratorItem(WMHashEnumerator *enumerator);
void *WMNextHashEnumeratorKey(WMHashEnumerator *enumerator);
Bool WMNextHashEnumeratorItemAndKey(WMHashEnumerator *enumerator, void **item, void **key);

/* ------------------------------------------------------------------ */
/* WMData: reference counted byte buffer                              */
/* ------------------------------------------------------------------ */

typedef struct W_Data WMData;

WMData *WMCreateDataWithCapacity(unsigned capacity);
WMData *WMCreateDataWithLength(unsigned length);	/* zero filled */
WMData *WMCreateDataWithBytes(const void *bytes, unsigned length);
WMData *WMCreateDataWithData(WMData *data);
WMData *WMRetainData(WMData *data);
void WMReleaseData(WMData *data);
const void *WMDataBytes(WMData *data);
void *WMGetDataBytesMutable(WMData *data);
void WMGetDataBytes(WMData *data, void *buffer);
void WMGetDataBytesWithLength(WMData *data, void *buffer, unsigned length);
void WMGetDataBytesWithRange(WMData *data, void *buffer, WMRange range);
WMData *WMGetSubdataWithRange(WMData *data, WMRange range);
Bool WMIsDataEqualToData(WMData *data, WMData *other);
unsigned WMGetDataLength(WMData *data);
void WMSetDataLength(WMData *data, unsigned length);
void WMAppendDataBytes(WMData *data, const void *bytes, unsigned length);
void WMAppendData(WMData *data, WMData *other);
void WMReplaceDataBytesInRange(WMData *data, WMRange range, const void *bytes);
void WMResetDataBytesInRange(WMData *data, WMRange range);
void WMSetData(WMData *data, WMData *other);
void WMSetDataFormat(WMData *data, unsigned format);
unsigned WMGetDataFormat(WMData *data);

/* ------------------------------------------------------------------ */
/* Notifications                                                      */
/* ------------------------------------------------------------------ */

typedef struct W_Notification WMNotification;
typedef struct W_NotificationQueue WMNotificationQueue;
typedef void WMNotificationObserverAction(void *observerData, WMNotification *notification);

typedef enum {
	WMPostWhenIdle = 1,
	WMPostASAP = 2,
	WMPostNow = 3
} WMPostingStyle;

typedef enum {
	WNCNotCoalesce = 0,
	WNCOnName = 1,
	WNCOnSender = 2
} WMNotificationCoalescing;

WMNotification *WMCreateNotification(const char *name, void *object, void *clientData);
void WMReleaseNotification(WMNotification *notification);
WMNotification *WMRetainNotification(WMNotification *notification);
void *WMGetNotificationClientData(WMNotification *notification);
void *WMGetNotificationObject(WMNotification *notification);
const char *WMGetNotificationName(WMNotification *notification);

/* name == NULL: any name; object == NULL: any object */
void WMAddNotificationObserver(WMNotificationObserverAction *observerAction,
			       void *observer, const char *name, void *object);
void WMPostNotification(WMNotification *notification);
void WMRemoveNotificationObserver(void *observer);
void WMRemoveNotificationObserverWithName(void *observer, const char *name, void *object);
void WMPostNotificationName(const char *name, void *object, void *clientData);

WMNotificationQueue *WMGetDefaultNotificationQueue(void);
WMNotificationQueue *WMCreateNotificationQueue(void);
void WMDequeueNotificationMatching(WMNotificationQueue *queue,
				   WMNotification *notification, unsigned mask);
void WMEnqueueNotification(WMNotificationQueue *queue, WMNotification *notification,
			   WMPostingStyle postingStyle);
void WMEnqueueCoalesceNotification(WMNotificationQueue *queue, WMNotification *notification,
				   WMPostingStyle postingStyle, unsigned coalesceMask);

/* ------------------------------------------------------------------ */
/* Event sources: timers, idle handlers and file descriptors          */
/* ------------------------------------------------------------------ */

typedef void *WMHandlerID;
typedef void WMInputProc(int fd, int mask, void *clientData);

enum {
	WIReadMask = 1 << 0,
	WIWriteMask = 1 << 1,
	WIExceptMask = 1 << 2
};

WMHandlerID WMAddTimerHandler(int milliseconds, WMCallback *callback, void *cdata);
WMHandlerID WMAddPersistentTimerHandler(int milliseconds, WMCallback *callback, void *cdata);
void WMDeleteTimerWithClientData(void *cdata);
void WMDeleteTimerHandler(WMHandlerID handlerID);
WMHandlerID WMAddIdleHandler(WMCallback *callback, void *cdata);
void WMDeleteIdleHandler(WMHandlerID handlerID);
/* every idle handler with this client data, as WMDeleteTimerWithClientData */
void WMDeleteIdleWithClientData(void *cdata);
WMHandlerID WMAddInputHandler(int fd, int condition, WMInputProc *proc, void *clientData);
void WMDeleteInputHandler(WMHandlerID handlerID);

/*
 * Runs one iteration of the event sources: due timers, idle handlers
 * (only when nothing else is pending) and ready file descriptors.
 * timeout_ms < 0 waits until something happens, 0 polls.
 * Returns True if any handler ran.
 */
Bool WHandleEvents(int timeout_ms);
Bool W_CheckTimerHandlers(void);
Bool W_CheckIdleHandlers(void);
Bool W_HaveTimerHandlers(void);
int W_MillisecondsToNextTimer(void);	/* -1 if none */

/*
 * For a loop of another's that runs the toolkit's (a compositor running
 * WMProcessEvents(scr, 0) from its own): wake is called when work comes
 * (a timer or an idle handler added, a notification queued, a view to
 * paint again), and WMEventLoopDelay() says in how many milliseconds to
 * run it next: 0 at once, -1 when nothing is due until wake is called.
 * Input handlers' file descriptors, which that loop does not watch, are
 * looked at often while there are some.
 */
void WMSetEventLoopWakeup(void (*wake)(void *data), void *data);
int WMEventLoopDelay(void);

/* ------------------------------------------------------------------ */
/* Property lists (OpenStep text format, as used by Window Maker)       */
/* ------------------------------------------------------------------ */

typedef struct W_PropList WMPropList;

WMPropList *WMCreatePLString(const char *str);
WMPropList *WMCreatePLData(WMData *data);
WMPropList *WMCreatePLDataWithBytes(const unsigned char *bytes, unsigned length);
WMPropList *WMCreatePLDataWithBytesNoCopy(unsigned char *bytes, unsigned length,
					   WMFreeDataProc *destructor);
WMPropList *WMCreatePLArray(WMPropList *elem, ...);	/* NULL terminated */
WMPropList *WMCreatePLDictionary(WMPropList *key, WMPropList *value, ...);

WMPropList *WMRetainPropList(WMPropList *plist);
void WMReleasePropList(WMPropList *plist);

void WMInsertInPLArray(WMPropList *plist, int index, WMPropList *item);
void WMAddToPLArray(WMPropList *plist, WMPropList *item);
void WMDeleteFromPLArray(WMPropList *plist, int index);
void WMRemoveFromPLArray(WMPropList *plist, WMPropList *item);
void WMPutInPLDictionary(WMPropList *plist, WMPropList *key, WMPropList *value);
void WMRemoveFromPLDictionary(WMPropList *plist, WMPropList *key);
WMPropList *WMMergePLDictionaries(WMPropList *dest, WMPropList *source, Bool recursive);
WMPropList *WMSubtractPLDictionaries(WMPropList *dest, WMPropList *source, Bool recursive);

int WMGetPropListItemCount(WMPropList *plist);
Bool WMIsPLString(WMPropList *plist);
Bool WMIsPLData(WMPropList *plist);
Bool WMIsPLArray(WMPropList *plist);
Bool WMIsPLDictionary(WMPropList *plist);
Bool WMIsPropListEqualTo(WMPropList *plist, WMPropList *other);

char *WMGetFromPLString(WMPropList *plist);	/* not a copy */
WMData *WMGetFromPLData(WMPropList *plist);
const unsigned char *WMGetPLDataBytes(WMPropList *plist);
int WMGetPLDataLength(WMPropList *plist);
WMPropList *WMGetFromPLArray(WMPropList *plist, int index);
WMPropList *WMGetFromPLDictionary(WMPropList *plist, WMPropList *key);
WMPropList *WMGetPLDictionaryKeys(WMPropList *plist);	/* new array */

WMPropList *WMShallowCopyPropList(WMPropList *plist);
WMPropList *WMDeepCopyPropList(WMPropList *plist);

WMPropList *WMCreatePropListFromDescription(const char *desc);
char *WMGetPropListDescription(WMPropList *plist, Bool indented);	/* new string */
WMPropList *WMReadPropListFromFile(const char *file);
WMPropList *WMReadPropListFromPipe(const char *command);
Bool WMWritePropListToFile(WMPropList *plist, const char *path);	/* atomic */

/* ------------------------------------------------------------------ */
/* User defaults ($XDG_CONFIG_HOME/waymaker/<domain>)                 */
/* ------------------------------------------------------------------ */

/*
 * Translations (i18n.c): the texts of a program are English, marked _(),
 * N_() where a table keeps them (translated where they show). Catalogs come
 * from po/<language>.po (tools/po2c), each a table of msgid, msgstr pairs
 * sorted by msgid; the list ends with a NULL language.
 */
typedef struct WMCatalog {
	const char *language;	/* "pt_BR", "ja" */
	int count;
	const char *const *strings;	/* count pairs: msgid, msgstr */
} WMCatalog;

void WMAddCatalogs(const WMCatalog *catalogs);
/* the text in the language of the session (Language in WMGLOBAL, else LC_ALL, LC_MESSAGES, LANG) */
const char *WMLocalizedString(const char *msgid);
/* "pt_BR", "ja"...; "" for English */
const char *WMGetLanguage(void);
/* another language from now on (tests, a login screen; programs take the session's), kept
 * over WMGLOBAL's; NULL: WMGLOBAL's or the locale's again at the next WMReloadLanguage */
void WMSetLanguage(const char *language);
/* Language in WMGLOBAL (else the locale's) read again: True when it changed; one set by
 * WMSetLanguage stays. The screen does it when WMGLOBAL changes, then posts
 * WMLanguageDidChangeNotification */
Bool WMReloadLanguage(void);
/* the language of the session is written from right to left (he, ar...) */
Bool WMLanguageIsRightToLeft(void);

#ifndef WM_NO_GETTEXT_MACROS
#ifndef _
#define _(text) WMLocalizedString(text)
#endif
#ifndef N_
#define N_(text) (text)
#endif
#endif

typedef struct W_UserDefaults WMUserDefaults;

extern const char *WMUserDefaultsDidChangeNotification;

WMUserDefaults *WMGetStandardUserDefaults(void);
WMUserDefaults *WMGetDefaultsFromPath(const char *path);
void WMSynchronizeUserDefaults(WMUserDefaults *database);
void WMSaveUserDefaults(WMUserDefaults *database);
void WMEnableUDPeriodicSynchronization(WMUserDefaults *database, Bool enable);
WMPropList *WMGetUDKeys(WMUserDefaults *database);
WMPropList *WMGetUDObjectForKey(WMUserDefaults *database, const char *defaultName);
void WMSetUDObjectForKey(WMUserDefaults *database, WMPropList *object, const char *defaultName);
void WMRemoveUDObjectForKey(WMUserDefaults *database, const char *defaultName);
char *WMGetUDStringForKey(WMUserDefaults *database, const char *defaultName);
int WMGetUDIntegerForKey(WMUserDefaults *database, const char *defaultName);
float WMGetUDFloatForKey(WMUserDefaults *database, const char *defaultName);
Bool WMGetUDBoolForKey(WMUserDefaults *database, const char *defaultName);
void WMSetUDStringForKey(WMUserDefaults *database, const char *value, const char *defaultName);
void WMSetUDIntegerForKey(WMUserDefaults *database, int value, const char *defaultName);
void WMSetUDFloatForKey(WMUserDefaults *database, float value, const char *defaultName);
void WMSetUDBoolForKey(WMUserDefaults *database, Bool value, const char *defaultName);
WMPropList *WMGetUDSearchList(WMUserDefaults *database);
void WMSetUDSearchList(WMUserDefaults *database, WMPropList *list);
/* a dictionary read over WMGLOBAL (another person's theme), no file touched; NULL: none */
void WMSetUDGlobalOverrides(WMUserDefaults *database, WMPropList *dictionary);
void WMReleaseUserDefaults(WMUserDefaults *database);

/* Application identity used by the defaults system */
void WMSetApplicationName(const char *name);
const char *WMApplicationName(void);
/* the identity of the application for the desktop: the Wayland app_id, which should be
 * the name of its .desktop file without ".desktop" ("wterm"); the application name if unset */
void WMSetApplicationID(const char *id);
const char *WMApplicationID(void);

#ifdef __cplusplus
}
#endif

#if defined(__GNUC__)
#pragma GCC visibility pop
#endif

#endif /* _WUTIL_H_ */
