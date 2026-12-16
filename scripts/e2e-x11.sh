#!/usr/bin/env bash
# Offscreen test of X11 apps, game input and the clipboard, using tests/testclient.c.
set -eu
cd "$(dirname "$0")/.."
unset CABIN_SESSION CABIN_PRIVATE_BUS  # run from within Cabin, it must not act on that session
bin=${CABIN_BIN:-build/cabin}
tc=$PWD/build/testclient
out=$PWD/build/e2e-x11; rm -rf "$out"; mkdir -p "$out"
x="env SDL_VIDEO_DRIVER=x11 $tc" w="env SDL_VIDEO_DRIVER=wayland $tc"
cat > "$out/script" <<S
stand 0 -1 0 0
# A mouse-look game, first on X11, then on Wayland
run $x $out/game-x11 lock
until x11=1
press E
until locked=1
type Hi
rel 12 -7
wait 300
press ctrl+Escape
until locked=0
wait 300
run $w $out/game-wl lock
until windows=2
until slots=2
press E
until locked=1
rel 3 4
wait 300
close
until windows=1
until slots=1
close
until windows=0
until slots=0
until mode=walk
# A game that switches to 1280x720 still fills the TV, and clicks still line up
run $x $out/res fullscreen 1280x720
until windows=1
until slots=1
press E
wait 1500
mouse 0.5 0.5
wait 100
click
wait 300
press super+F
wait 800
shot $out/720p.png
press super+F
wait 600
close
until windows=0
until slots=0
# Clipboard: X11 to Wayland
run $x $out/copy-x11 copy from-x11
until windows=1
until slots=1
press E
wait 1200
type c
wait 500
run $w $out/paste-wl paste copy from-wayland
until windows=2
until slots=2
wait 1000
type v
wait 800
type c
wait 500
# ...and Wayland to X11
run $x $out/paste-x11 paste
until windows=3
wait 1000
type v
wait 800
# Killing Xwayland takes down X11 apps only, and the next one gets a new server
sh pkill -9 -P \$PPID Xwayland
until windows=1
until slots=1
until active=2
run $x $out/after
until windows=2
until slots=2
until x11=1
quit
S
SDL_VIDEO_DRIVER=offscreen timeout 120 "$bin" --script "$out/script" > "$out/log" 2>&1 < /dev/null ||
  { echo "FAIL script"; grep -E '^cabin|ERROR|runtime error' "$out/log"; exit 1; }
! grep -qE 'ERROR: Address|runtime error' "$out/log" || { grep -E 'ERROR|runtime error' "$out/log"; exit 1; }
has() { grep -qx -- "$2" "$out/$1" && echo "ok   $3" || { echo "FAIL $3; $1 has:"; cat "$out/$1"; exit 1; }; }
has game-x11 "driver x11" "X11 game runs on X11"
has game-x11 "text H" "X11 game receives typed text"
has game-x11 "rel 12 -7" "X11 game receives raw mouse motion"
has game-wl "rel 3 4" "Wayland game receives raw mouse motion"
has game-x11 "quit" "X11 window closes politely"
has res "size 1280x720" "game can switch resolution"
has res "button 1 640 360" "clicks line up after the switch"
has paste-wl "paste from-x11" "clipboard X11 -> Wayland"
has paste-x11 "paste from-wayland" "clipboard Wayland -> X11"
has after "driver x11" "X11 recovers after Xwayland is killed"
