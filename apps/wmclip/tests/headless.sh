#!/bin/sh
# headless.sh -- wmclip against a real Waymaker, headless, on a bus of its own
#
#   make check       (needs TOP: src/waymaker built, dbus-run-session)
#
# Waymaker runs with the headless backend and the pixman renderer under a
# private session bus, so nothing reaches the desktop of whoever runs it.
# What is checked: a text and an image copied and pasted back, under the
# types a text and an image are pasted as; a copy kept by Waymaker with no
# wmclip left running; one served by wmclip kept when it quits; the
# primary selection; a change seen by watch; a copy pasted once, kept by
# no one; the clipboard cleared.
#
# SPDX-License-Identifier: GPL-3.0-or-later

set -u
here=$(cd "$(dirname "$0")/.." && pwd)
# Waymaker's tree, given by the Makefile (TOP)
top=${TOP:-}
if [ -z "$top" ]; then
	echo "tests/headless.sh: TOP (Waymaker's tree) not given: skipped"
	exit 0
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/wmclip-headless.XXXXXX")
failed=0

if [ "${WMCLIP_HEADLESS_INNER:-}" = "" ]; then
	if [ ! -x "$top/src/waymaker" ]; then
		echo "tests/headless.sh: $top/src/waymaker not built: skipped"
		exit 0
	fi
	if ! command -v dbus-run-session >/dev/null 2>&1; then
		echo "tests/headless.sh: no dbus-run-session: skipped"
		exit 0
	fi
	WMCLIP_HEADLESS_INNER=1 exec dbus-run-session -- sh "$0" "$@"
fi

check() {
	if eval "$2"; then
		echo "  ok   $1"
	else
		echo "  FAIL $1"
		failed=1
	fi
}

# until the command succeeds, for at most two seconds (what another process does comes when it comes)
soon() {
	i=0
	while ! eval "$1" && [ $i -lt 20 ]; do
		sleep 0.1
		i=$((i + 1))
	done
	eval "$1"
}

# the text on the clipboard is $1 (the options of paste after it)
pasted() {
	want=$1
	shift
	[ "$($clip paste -t text "$@" 2>/dev/null)" = "$want" ]
}

mkdir -p "$work/config" "$work/runtime"
chmod 700 "$work/runtime"
export XDG_CONFIG_HOME="$work/config" XDG_CACHE_HOME="$work/cache" XDG_RUNTIME_DIR="$work/runtime"
unset WAYLAND_DISPLAY DISPLAY

(cd "$top/src" && WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 exec ./waymaker >"$work/waymaker.log" 2>&1) &
wm=$!
i=0
while ! grep -q "WAYLAND_DISPLAY=" "$work/waymaker.log" 2>/dev/null && [ $i -lt 100 ]; do
	sleep 0.1
	i=$((i + 1))
done
WAYLAND_DISPLAY=$(sed -n 's/.*WAYLAND_DISPLAY=\([A-Za-z0-9_-]*\).*/\1/p' "$work/waymaker.log" | head -n 1)
export WAYLAND_DISPLAY
if [ -z "$WAYLAND_DISPLAY" ]; then
	echo "tests/headless.sh: Waymaker did not start (see $work/waymaker.log)"
	kill $wm 2>/dev/null
	exit 1
fi
cd "$here" || exit 1
clip=./wmclip
# a PNG of one green pixel
printf '\211\120\116\107\015\012\032\012\000\000\000\015\111\110\104\122\000\000\000\001\000\000\000\001\010\002\000\000\000\220\167\123\336\000\000\000\014\111\104\101\124\170\234\143\370\317\300\000\000\003\001\001\000\311\376\222\357\000\000\000\000\111\105\116\104\256\102\140\202' >"$work/pixel.png"

echo "tests/headless.sh (Waymaker on $WAYLAND_DISPLAY)"

# a text: kept by Waymaker, no wmclip left serving it
$clip copy hello clipboard
check "copy: no wmclip left running" "! pgrep -f '^$clip copy' >/dev/null"
check "paste: the text" "[ \"\$($clip paste)\" = 'hello clipboard' ]"
$clip paste --list-types >"$work/types"
check "a text under the names of a text" "grep -qx 'text/plain;charset=utf-8' '$work/types' && grep -qx 'UTF8_STRING' '$work/types'"
check "paste --type text" "[ \"\$($clip paste -t text)\" = 'hello clipboard' ]"

# from the standard input, the newline at its end left or taken off
printf 'line\n' | $clip copy
check "copy from a pipe: as it came" "[ \"\$($clip paste | od -An -c | tr -d ' ')\" = 'line\\n' ]"
printf 'line\n' | $clip copy -n
check "copy --trim-newline" "[ \"\$($clip paste | od -An -c | tr -d ' ')\" = 'line' ]"

# an image: its type from its bytes, the same bytes back
$clip copy <"$work/pixel.png"
check "an image: its type from its bytes" "$clip paste --list-types | grep -qx 'image/png'"
$clip paste -t image >"$work/back.png"
check "paste --type image: the same bytes" "cmp -s '$work/pixel.png' '$work/back.png'"
check "a type not offered: refused" "! $clip paste -t audio 2>/dev/null"

# served by wmclip (--foreground); kept by Waymaker once it quits
$clip copy -f served by wmclip &
served=$!
check "--foreground: served" "soon \"pasted 'served by wmclip'\""
kill $served
wait $served 2>/dev/null
check "kept after wmclip quits" "soon \"pasted 'served by wmclip'\""

# the primary selection: served in the background, until another copy
$clip copy -p selected text
check "primary: pasted" "soon \"pasted 'selected text' -p\""
check "primary: the clipboard untouched" "pasted 'served by wmclip'"
$clip copy -p another
check "primary: the newer copy" "soon \"pasted another -p\""
check "primary: the older wmclip gone" "soon \"[ \\\$(pgrep -f '^$clip copy -p' | wc -l) -eq 1 ]\""

# watch: the command run now and at each change, what is on it on its input
$clip watch sh -c 'cat >>"$0"; echo "|$CLIPBOARD_STATE" >>"$0"' "$work/watched" &
watcher=$!
check "watch: what is on it now" "soon \"grep -qs 'served by wmclip|data' '$work/watched'\""
$clip copy first change
check "watch: a change" "soon \"grep -qs 'first change|data' '$work/watched'\""
# pasted once: the watcher told it is a secret, not given it (nor spending it); Waymaker keeps it not
$clip copy -o only once
check "watch: a copy to paste once is sensitive" "soon \"grep -qs '^|sensitive' '$work/watched'\""
check "watch: not given it" "! grep -qs 'only once' '$work/watched'"
check "paste-once: pasted" "pasted 'only once'"
check "paste-once: then nothing, not kept" "soon \"! $clip paste 2>/dev/null\""
check "paste-once: no wmclip left" "soon \"! pgrep -f '^$clip copy -o' >/dev/null\""
$clip copy after once
check "watch: a copy after it" "soon \"grep -qs 'after once|data' '$work/watched'\""
$clip clear
check "watch: cleared" "soon \"grep -qs '^|nil' '$work/watched'\""
kill $watcher
wait $watcher 2>/dev/null

# cleared: nothing to paste
check "clear: nothing pasted" "! $clip paste 2>/dev/null"
$clip clear -p
check "clear --primary: nothing selected" "soon \"! $clip paste -p 2>/dev/null\""
check "clear --primary: no wmclip left" "soon \"! pgrep -f '^$clip copy' >/dev/null\""

kill $wm 2>/dev/null
wait $wm 2>/dev/null
if [ $failed -ne 0 ]; then
	echo "FAILED (the files in $work)"
	exit 1
fi
rm -rf "$work"
echo "all tests passed"
