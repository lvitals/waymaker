# wmclip

The clipboard of Waymaker from the command line, on libwings: what is
copied from a pipe, pasted into one, watched.

```
wmclip copy Hello world            # the words given
ls ~/Downloads | wmclip copy       # the standard input
wmclip copy < picture.png          # its type from its bytes: image/png
wmclip paste > clipboard.txt
wmclip paste --list-types
wmclip paste -t image > picture.png
wmclip paste | sort | wmclip copy
wmclip copy --primary selected     # the primary selection (the middle button)
wmclip copy -o "$password"         # pasted once, then gone, never kept
wmclip watch sh -c 'cat >> ~/clips.log'
wmclip clear
```

- a copy outlives wmclip: Waymaker keeps it (`KeepClipboard` on the
  session bus, the bytes read from a file at once), so no wmclip is left
  running; on another compositor, or for the primary selection, wmclip
  serves it in the background until another program copies
  (`--foreground`: not in the background, and Waymaker keeps it when
  wmclip quits);
- `--paste-once`: served by wmclip, taken off after the first paste, and
  marked secret (`x-kde-passwordManagerHint`), so neither Waymaker nor a
  clipboard manager reads it (which would spend it) or keeps it;
- the type of a copy is the one given (`--type`), else the one its bytes
  say: the magic rules of shared-mime-info, else text or binary; a text
  is offered under each name a text is pasted as (`text/plain;charset=utf-8`,
  `text/plain`, `UTF8_STRING`, `STRING`, `TEXT`);
- `paste` asks for a text first, else the first type it is offered in;
  `--type text`, `--type image`: the first of those;
- `watch` runs its command at each change (only when the compositor says
  something changed: nothing is polled), what is on the clipboard on its
  standard input, `CLIPBOARD_STATE` `data`, `nil` (empty) or `sensitive`
  (a password manager's copy: not given), `CLIPBOARD_TYPE` the type given;
- no window: `ext-data-control-v1`, else `zwlr-data-control-v1`
  (`WClipboard.h` of libwings, on its own Wayland wire: no libwayland).

```
make
make check                         # against a real Waymaker, headless
sudo make install PREFIX=/usr
```
