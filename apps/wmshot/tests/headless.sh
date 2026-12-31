#!/bin/sh
# headless.sh -- wmshot against a real Waymaker, headless, on a bus of its own
#
#   make check-headless       (needs TOP: src/waymaker and apps/wterm/wterm built, dbus-run-session)
#
# Waymaker runs with the headless backend and the pixman renderer under a
# private session bus, so nothing reaches the desktop of whoever runs it.
# What is checked: wlr-screencopy and ext-image-copy-capture give the same
# pixels, whole and for a part of a monitor; the countdown shows in the
# OSD and is gone after; a covered window is captured alone, its content
# without its frame.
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
work=$(mktemp -d "${TMPDIR:-/tmp}/wmshot-headless.XXXXXX")
failed=0

if [ "${WMSHOT_HEADLESS_INNER:-}" = "" ]; then
	for need in "$top/src/waymaker" "$top/apps/wterm/wterm"; do
		if [ ! -x "$need" ]; then
			echo "tests/headless.sh: $need not built: skipped"
			exit 0
		fi
	done
	if ! command -v dbus-run-session >/dev/null 2>&1; then
		echo "tests/headless.sh: no dbus-run-session: skipped"
		exit 0
	fi
	WMSHOT_HEADLESS_INNER=1 exec dbus-run-session -- sh "$0" "$@"
fi

check() {
	if eval "$2"; then
		echo "  ok   $1"
	else
		echo "  FAIL $1"
		failed=1
	fi
}

# the width and height of a PNG, from its IHDR
png_size() {
	od -An -tu1 -j16 -N8 "$1" | awk '{ printf "%d %d\n", $1*16777216+$2*65536+$3*256+$4, $5*16777216+$6*65536+$7*256+$8 }'
}

mkdir -p "$work/config/waymaker" "$work/runtime" "$work/pictures"
chmod 700 "$work/runtime"
echo "{ Notify = NO; SaveDirectory = \"$work/pictures\"; }" > "$work/config/waymaker/WMShot"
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

"$top/apps/wterm/wterm" +bc -e sh -c 'echo FIRST WINDOW; sleep 60' >/dev/null 2>&1 &
t1=$!
sleep 1.5
"$top/apps/wterm/wterm" +bc -e sh -c 'echo SECOND ON TOP; sleep 60' >/dev/null 2>&1 &
t2=$!
sleep 2

echo "tests/headless.sh (Waymaker on $WAYLAND_DISPLAY)"
./wmshot --screen --save -o "$work/sc.png" >/dev/null
WMSHOT_CAPTURE=ext ./wmshot --screen --save -o "$work/ext.png" >/dev/null
check "ext-image-copy-capture gives screencopy's pixels" 'cmp -s "$work/sc.png" "$work/ext.png"'
./wmshot --geometry "100,50 300x200" --save -o "$work/region.png" >/dev/null
WMSHOT_CAPTURE=ext ./wmshot --geometry "100,50 300x200" --save -o "$work/region-ext.png" >/dev/null
check "a part of a monitor (capture_output_region) as cut from the whole" \
	'cmp -s "$work/region.png" "$work/region-ext.png"'
check "the part is 300 x 200" '[ "$(png_size "$work/region.png")" = "300 200" ]'

./wmshot --screen --delay 3 --save -o "$work/late.png" >/dev/null &
sleep 1.4
WMSHOT_TEST_SHOW_ALL=1 ./wmshot --screen --save -o "$work/during.png" >/dev/null
wait $!
WMSHOT_TEST_SHOW_ALL=1 ./wmshot --screen --save -o "$work/after.png" >/dev/null
check "the countdown shows during the delay" '! cmp -s "$work/during.png" "$work/after.png"'
check "and is gone in the picture taken" 'cmp -s "$work/late.png" "$work/after.png"'

line=$(./wmshot --list-windows | awk -F'\t' '$1 == 1 { print $2 }')
geometry=$line
./wmshot --window-id 1 --save -o "$work/alone.png" >/dev/null
./wmshot --geometry "$geometry" --save -o "$work/covered.png" >/dev/null
check "the window listed first is covered by the second" '[ -n "$geometry" ]'
check "captured alone, not as the screen shows it" '! cmp -s "$work/alone.png" "$work/covered.png"'
check "alone, as large as its frame" \
	'[ "$(png_size "$work/alone.png")" = "$(png_size "$work/covered.png")" ]'
./wmshot --window-id 1 --no-frame --save -o "$work/bare.png" >/dev/null
check "without its frame, shorter" \
	'[ "$(png_size "$work/bare.png" | cut -d" " -f2)" -lt "$(png_size "$work/alone.png" | cut -d" " -f2)" ]'
./wmshot --screen --save -o "$work/still.png" >/dev/null
check "and left where it was, still covered" 'cmp -s "$work/sc.png" "$work/still.png"'

# a second of the screen recorded at 10 frames a second, as YUV4MPEG2: its header and 10 frames
./wmshot --screen --record "$work/rec.y4m" --fps 10 --duration 1 >/dev/null 2>&1
check "a recording: YUV4MPEG2 of the monitor's size" 'head -n 1 "$work/rec.y4m" | grep -q "^YUV4MPEG2 W1280 H800 F10:1"'
header=$(head -n 1 "$work/rec.y4m" | wc -c)
check "ten frames in a second" '[ "$(wc -c < "$work/rec.y4m")" -eq $((header + 10 * (6 + 1280 * 800 * 3 / 2))) ]'

# a picture pinned, then a window opened over where it is: the picture stays on top
./wmshot --file tests/in.png --pin >/dev/null 2>&1 &
pinned=$!
sleep 1.5
pin=$(./wmshot --list-windows | awk -F'\t' '$3 == "wmshot-pinned" { print $1 "\t" $2 }' | head -n 1)
check "the pinned picture is a window of its own (wmshot-pinned)" '[ -n "$pin" ]'
"$top/apps/wterm/wterm" +bc -g 200x60 -e sh -c 'sleep 60' >/dev/null 2>&1 &
t3=$!
sleep 1.5
if [ -n "$pin" ]; then
	./wmshot --window-id "$(echo "$pin" | cut -f1)" --save -o "$work/pin-alone.png" >/dev/null
	./wmshot --geometry "$(echo "$pin" | cut -f2)" --save -o "$work/pin-shown.png" >/dev/null
	check "and stays over a window opened after it" 'cmp -s "$work/pin-alone.png" "$work/pin-shown.png"'
fi
kill $pinned $t3 2>/dev/null

# the Screenshot portal answered by wmshot (not interactive: every monitor, the file's uri)
if [ -x "$top/apps/portal/xdg-desktop-portal-waymaker" ] && command -v gdbus >/dev/null 2>&1; then
	PATH="$here:$PATH" "$top/apps/portal/xdg-desktop-portal-waymaker" >/dev/null 2>&1 &
	portal=$!
	sleep 0.5
	answer=$(PATH="$here:$PATH" timeout 20 gdbus call --session --dest org.freedesktop.impl.portal.desktop.waymaker \
		--object-path /org/freedesktop/portal/desktop --method org.freedesktop.impl.portal.Screenshot.Screenshot \
		/org/freedesktop/portal/desktop/request/1_1/t1 test "" "{'interactive': <false>}" 2>&1)
	check "the Screenshot portal answers with the file saved" 'echo "$answer" | grep -q "(uint32 0, {.uri.: <.file://"'
	kill $portal 2>/dev/null
fi

kill $t1 $t2 2>/dev/null
kill $wm 2>/dev/null
wait 2>/dev/null
if [ $failed -ne 0 ]; then
	echo "tests/headless.sh: FAILED (kept in $work)"
	exit 1
fi
rm -rf "$work"
echo "tests/headless.sh: all passed"
