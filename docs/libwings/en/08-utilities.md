# 8. Utilities, settings and translations

Everything here is in `WINGs/WUtil.h` and works without a screen (command
line tools and tests use it alone).

## Memory and strings

| Function | Purpose |
|---|---|
| `wmalloc(size)` | zero filled memory; aborts the program when there is none (no check needed) |
| `wrealloc`, `wfree` | resize, free (`wfree(NULL)` is fine) |
| `wretain`, `wrelease` | reference counted blocks |
| `wstrdup`, `wstrndup` | copies |
| `wstrprintf(fmt, ...)` | a new formatted string |
| `wstrconcat(a, b)` | a new string `a` + `b` |
| `wstrappend(dst, src)` | appends, reallocating `dst` |
| `wstrlcpy`, `wstrlcat` | bounded copies |
| `wtrimspace(s)` | a new string without the spaces around |
| `wshellquote(s)` | a new string quoted for `/bin/sh` |
| `wtokensplit(cmd, &argv, &argc)`, `wtokenjoin`, `wtokenfree` | a command line split with its quoting |

### UTF-8

Texts are UTF-8 everywhere; lengths and offsets are in bytes.

| Function | Purpose |
|---|---|
| `wutf8_decode(s, len, &cp)` | the code point at `s`; returns its bytes |
| `wutf8_encode(cp, out)` | bytes of a code point |
| `wutf8_next(s, len)`, `wutf8_prev(s, pos)` | bytes of the character after/before |
| `wutf8_length(s)` | number of code points |

### Messages

`wmessage`, `wwarning`, `werror`, `wsyserror`, `wsyserrorwithcode`,
`wfatal` print to standard error with the program's name;
`wsetmessagehook(hook)` sends them elsewhere.

### Files and paths

| Function | Purpose |
|---|---|
| `wgethomedir()` | the home folder |
| `wexpandpath(path)` | a new path with `~` and `$VAR` expanded |
| `wfindfile(paths, file)`, `wfindfileinlist`, `wfindfileinarray` | a file in a list of folders (`:` separated) |
| `wfileuri(path)`, `wpathfromfileuri(uri)` | `file://` URIs and back |
| `wmkdirhier(path)`, `wrmdirhier(path)` | create or remove a folder tree |
| `wgetmilliseconds()` | a monotonic clock, for timing |
| `wusleep(usec)` | sleeps (never in the main loop of a window) |

### XDG folders

```c
char *conf = wxdguserdir(WXDGConfig, "myapp");          /* ~/.config/myapp, new */
char *found = wxdgfindfile(WXDGData, "myapp/data.txt"); /* first readable: user's, then system's */
WMArray *dirs = wxdgsearchpath(WXDGData, "icons");      /* user's first */
```

Kinds: `WXDGData`, `WXDGConfig`, `WXDGState`, `WXDGCache`. The Waymaker
folders: `wuserconfigpath()` (`~/.config/waymaker`), `wuserdatapath()`,
`wsystemconfigpath()`, `wdefaultspathfordomain(domain)`,
`wglobaldefaultspathfordomain(domain)`; `wsetconfigsubdir(name)` changes the
`waymaker` part (rarely). The user's named folders (Pictures, Downloads...):
`WMUserDirectory("PICTURES", "Pictures")` in `WDesktop.h`.

## Collections

### `WMArray` — a growing array of pointers

```c
WMArray *names = WMCreateArrayWithDestructor(8, wfree);   /* frees items it removes */
WMAddToArray(names, wstrdup("one"));
char *s;
WMArrayIterator i;
WM_ITERATE_ARRAY(names, s, i)
	puts(s);
WMFreeArray(names);
```

| Function | Purpose |
|---|---|
| `WMCreateArray`, `WMCreateArrayWithDestructor`, `WMCreateArrayWithArray`, `WMDuplicateArray` | creating |
| `WMAddToArray`, `WMInsertInArray`, `WMReplaceInArray`, `WMAppendArray` | adding |
| `WMGetFromArray(a, i)`, `WMGetArrayItemCount` | reading |
| `WMDeleteFromArray(a, i)` (calls the destructor), `WMRemoveFromArray(a, item)`, `WMRemoveFromArrayMatching`, `WMPopFromArray` (no destructor), `WMEmptyArray` | removing |
| `WMFindInArray(a, match, data)`, `WMGetFirstInArray`, `WMCountInArray` | searching (`WM_NOTFOUND` when absent) |
| `WMSortArray(a, compare)` | stable sort |
| `WMMapArray`, `WMGetSubarrayWithRange` | others |
| `WM_ITERATE_ARRAY`, `WM_ETARETI_ARRAY`, `WMArrayFirst`, `WMArrayNext`, `WMArrayLast`, `WMArrayPrevious` | iteration (forward, backward) |
| `WMFreeArray` | frees the array (and its items through the destructor) |

### `WMHashTable`

```c
WMHashTable *t = WMCreateHashTable(WMStringHashCallbacks);   /* copies string keys */
WMHashInsert(t, "key", value);
void *v = WMHashGet(t, "key");
WMHashEnumerator e = WMEnumerateHashTable(t);
void *item, *key;
while (WMNextHashEnumeratorItemAndKey(&e, &item, &key))
	use(key, item);
WMFreeHashTable(t);
```

Key kinds: `WMIntHashCallbacks`, `WMStringHashCallbacks`,
`WMStringPointerHashCallbacks` (keys not copied), or callbacks of one's own.
Also `WMHashRemove`, `WMHashGetItemAndKey`, `WMCountHashTable`,
`WMResetHashTable`, `WMNextHashEnumeratorItem`, `WMNextHashEnumeratorKey`.

### `WMData` — a byte buffer

`WMCreateDataWithBytes`, `WMCreateDataWithLength`,
`WMCreateDataWithCapacity`, `WMCreateDataWithData`, `WMDataBytes`,
`WMGetDataBytesMutable`, `WMGetDataLength`, `WMSetDataLength`,
`WMAppendDataBytes`, `WMAppendData`, `WMReplaceDataBytesInRange`,
`WMResetDataBytesInRange`, `WMGetSubdataWithRange`, `WMGetDataBytes`...,
`WMIsDataEqualToData`, `WMSetDataFormat`, `WMRetainData`, `WMReleaseData`.
Used by selections, drag and drop and property lists.

## Property lists

The text format of Window Maker (and OpenStep) for structured data: strings,
data, arrays and dictionaries.

```
{
  Name = "My Server";
  Port = 22;
  Folders = ("/srv", "/home");
}
```

```c
WMPropList *pl = WMReadPropListFromFile(path);         /* NULL: none or malformed */
WMPropList *key = WMCreatePLString("Name");
WMPropList *value = WMGetFromPLDictionary(pl, key);
if (value && WMIsPLString(value))
	puts(WMGetFromPLString(value));                    /* not a copy */
WMReleasePropList(key);

key = WMCreatePLString("Port");
value = WMCreatePLString("2222");
WMPutInPLDictionary(pl, key, value);                   /* the dictionary retains both */
WMReleasePropList(key);
WMReleasePropList(value);
WMWritePropListToFile(pl, path);                       /* atomic */
WMReleasePropList(pl);
```

| Group | Functions |
|---|---|
| creating | `WMCreatePLString`, `WMCreatePLData`, `WMCreatePLDataWithBytes`, `WMCreatePLDataWithBytesNoCopy`, `WMCreatePLArray(e1, e2, ..., NULL)`, `WMCreatePLDictionary(k1, v1, ..., NULL)`, `WMCreatePropListFromDescription(text)` |
| reading | `WMIsPLString`, `WMIsPLData`, `WMIsPLArray`, `WMIsPLDictionary`, `WMGetFromPLString`, `WMGetFromPLData`, `WMGetPLDataBytes`, `WMGetPLDataLength`, `WMGetFromPLArray`, `WMGetFromPLDictionary`, `WMGetPLDictionaryKeys`, `WMGetPropListItemCount`, `WMIsPropListEqualTo` |
| changing | `WMAddToPLArray`, `WMInsertInPLArray`, `WMDeleteFromPLArray`, `WMRemoveFromPLArray`, `WMPutInPLDictionary`, `WMRemoveFromPLDictionary`, `WMMergePLDictionaries`, `WMSubtractPLDictionaries` |
| copies | `WMShallowCopyPropList`, `WMDeepCopyPropList` |
| files and text | `WMReadPropListFromFile`, `WMReadPropListFromPipe`, `WMWritePropListToFile`, `WMGetPropListDescription` (*new*) |
| references | `WMRetainPropList`, `WMReleasePropList` |

Containers retain what is put in them: release your own reference after
putting.

## User defaults (settings)

The program's settings live in `$XDG_CONFIG_HOME/waymaker/<ApplicationName>`
as a property list dictionary. Reading falls back to the global domain
`WMGLOBAL` and the system's copy (`/etc/xdg/waymaker`).

```c
WMUserDefaults *ud = WMGetStandardUserDefaults();
int width = WMGetUDIntegerForKey(ud, "WindowWidth");      /* 0 when absent */
Bool hidden = WMGetUDBoolForKey(ud, "ShowHidden");
char *theme = WMGetUDStringForKey(ud, "Theme");           /* not a copy; NULL when absent */
WMSetUDBoolForKey(ud, True, "ShowHidden");
WMSaveUserDefaults(ud);                                   /* written now */
```

| Function | Purpose |
|---|---|
| `WMGetStandardUserDefaults()` | the program's domain (with `WMGLOBAL` behind it) |
| `WMGetDefaultsFromPath(path)` | another file |
| `WMGetUDObjectForKey`, `WMSetUDObjectForKey`, `WMRemoveUDObjectForKey`, `WMGetUDKeys` | any property list value |
| `WMGetUDStringForKey`, `WMGetUDIntegerForKey`, `WMGetUDFloatForKey`, `WMGetUDBoolForKey` and the `Set` ones | typed values |
| `WMSaveUserDefaults`, `WMSynchronizeUserDefaults`, `WMEnableUDPeriodicSynchronization` | writing and reading again |
| `WMGetUDSearchList`, `WMSetUDSearchList` | the domains read, in order |
| `WMSetUDGlobalOverrides` | a dictionary read over `WMGLOBAL` (a preview of a theme) |
| `WMReleaseUserDefaults` | for `WMGetDefaultsFromPath` |

`WMUserDefaultsDidChangeNotification` is posted when the file changed on
disk (another program wrote it).

Use `WMGetUDObjectForKey` to tell "absent" from "0" or "NO".

### Keys of `WMGLOBAL` the toolkit reads

| Key | Meaning |
|---|---|
| `SystemFont`, `BoldSystemFont`, `MonospaceFont`, `DefaultFontSize` | the system's fonts |
| `UIZoom` | the zoom new windows start with |
| `WidgetColors` | `gtk`, `qt` or `desktop`: colors from the desktop's theme |
| `WidgetBackColor`, `WidgetTextColor`, `WidgetBaseColor`, `WidgetSelectedColor`, `WidgetSelectedTextColor`, `WidgetAccentColor` | colors of the theme (WPrefs writes them); without `WidgetBackColor`, the NeXT gray, whose chosen rows `WidgetSelectedColor` still colors |
| `ScrollerStyle` | `nextstep` (default) or `macos` |
| `ScrollerPosition`, `ScrollerVisibility` | `right` (default) or `left`; `automatic` (default: over the content, shown as it scrolls) or `always` (their own column): every list, scroll view, text and browser; a program placing its own asks `WMDefaultScrollersOnLeft`, `WMDefaultScrollersAlwaysShown` |
| `StrongQuotes` | `YES` (monospace), `All`, `NO` |
| `Language` | the session's language |
| `IconTheme` | the icon theme |
| `Terminal` | the terminal programs with `Terminal=true` run in |
| `FilePanelView`, `FilePanelColumns` | the file panels' view |
| `TitleBarStyle`, `TitleBarButtons`, `TitleBarFont`, `TitleBarFontSize`, `TitleBarHeight` | the title bars libwings draws |
| `TouchscreenNaturalScrolling` | the direction of two finger scrolling |
| `MenuStyle`, `MenuTitleBack`, `MenuTitleFont`, `MenuTextFont`, `HighlightColor`... | the menus' look (the session's style) |

A program does not write these; it reads them through the functions of the
toolkit (fonts, colors, zoom) and follows their changes through the
notifications of [chapter 6](06-drawing.md#theme-changes).

## Translations

Texts are written in English in the code and marked:

```c
WMSetButtonText(ok, _("Apply"));                   /* translated here */
static const char *const kinds[] = { N_("Small"), N_("Large") };   /* marked, kept English */
WMAddPopUpButtonItem(p, _(kinds[i]));              /* translated where shown */
```

`_()` is `WMLocalizedString`; `N_()` only marks a text for extraction.
Rules:

- Whole sentences, with `%s` and `%d` for what changes:
  `wstrprintf(_("Can not copy %s: %s"), name, why)`. Never glue pieces of
  sentences: word order differs between languages.
- No text in images.
- Sizes from the text (boxes, `WMLettersWidth`), never fixed widths for a
  text: translations are often 30% longer.

### Catalogs

1. Extract the texts: `po2c -x po/myapp.pot *.c` (the `pot` target of the
   Makefile in [chapter 1](01-introduction.md#building-an-application)).
2. Translate into `po/<language>.po` (`pt_BR.po`, `de.po`...), the usual
   gettext format.
3. Generate the catalog: `po2c MyAppCatalogs catalog.c po/*.po` — a C file
   with every language, compiled into the program (nothing to install).
4. Register it at start, after `WMInitializeApplication`:

```c
extern const WMCatalog MyAppCatalogs[];   /* from catalog.c */
...
WMAddCatalogs(MyAppCatalogs);
```

### The language

| Function | Purpose |
|---|---|
| `WMGetLanguage()` | `"pt_BR"`, `"ja"`..., `""` for English |
| `WMLanguageIsRightToLeft()` | Hebrew, Arabic...: lay out from the right |
| `WMSetLanguage(lang)` | another language from now on (tests, a login screen) |
| `WMReloadLanguage()` | read `Language` again (the screen does it) |

The language is `Language` of `WMGLOBAL`, else the locale (`LC_ALL`,
`LC_MESSAGES`, `LANG`). When the person changes it, the screen posts
`WMLanguageDidChangeNotification`: a window that lives long sets its texts
again and calls `WMRelayoutWindow`.

```c
static void languageChanged(void *observer, WMNotification *n)
{
	App *app = observer;

	WMSetWindowTitle(app->win, _("Hello"));
	WMSetButtonText(app->ok, _("Say Hello"));
	WMRelayoutWindow(app->win);
}
WMAddNotificationObserver(languageChanged, app, WMLanguageDidChangeNotification, NULL);
```

## Interfaces for the engines

The engines built on libwings (Sextant, the web engine, and Quill, the
documents) reach it only through public headers: nothing of libwings is
copied into them and no private header of it is included. These are
installed with the others (`ENGINE_HEADERS` in the Makefile); any
program may use them too.

| Header | Gives |
|---|---|
| `WCompress.h` | CRC-32, Adler-32, deflate and inflate, zlib streams, Brotli decoding (`WMBrotliDecode`) |
| `WPath.h` | matrices, paths, flattening, strokes, the rasterizer's coverage, clip masks, gradients |
| `WFontFile.h` | font files (TrueType, OpenType, CFF, Type 1) from disk or memory, glyphs by code, name or CID, outlines and metrics |
| `WSystemFonts.h` | the installed fonts (`W_FindSystemFont`, `W_FallbackFont`, `W_SystemFamilyForGeneric`): what depends on the machine, so the web engine's core asks its platform instead (`SXPlatform.h`, `webportwings.c`) and `make check-layers` keeps it so |
| `WBidi.h` | the Unicode Bidirectional Algorithm: classes, a paragraph's direction, the visual order of a line; the web engine gets the classes from its platform (`bidiClass` in `SXPlatform.h`), not from here |
| `WXML.h` | the small XML reader and writer (SVG, menus, small files of known shape) |
| `WCrypto.h` | hashes and ciphers; today MD5 |

```c
#include <WINGs/WCrypto.h>

unsigned char digest[WMMd5Size];
WMMd5 md5;

WMMd5Init(&md5);
WMMd5Update(&md5, header, headerSize);	/* as many pieces as there are */
WMMd5Update(&md5, body, bodySize);
WMMd5Final(&md5, digest);
/* or at once: WMMd5Digest(data, size, digest) */
```
