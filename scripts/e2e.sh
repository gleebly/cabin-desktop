#!/usr/bin/env bash
# Offscreen end-to-end test with real Wayland clients. Needs alacritty.
# Screenshots land in build/e2e/. X11 and game input are covered by e2e-x11.sh.
set -eu
cd "$(dirname "$0")/.."
unset CABIN_SESSION CABIN_PRIVATE_BUS  # run from within Cabin, it must not act on that session
bin=${CABIN_BIN:-build/cabin}
out=$PWD/build/e2e; rm -rf "$out"; mkdir -p "$out"
cat > "$out/script" <<S
shot $out/spawn.png
# Input: typed text must reach the app, shell shortcuts must not
run alacritty
until windows=1
wait 1000
stand 0 -1 0 0
press E
until mode=focus
wait 700
type echo fF1 > $out/typed
press Return
# Clicks land where the cursor is: ask the terminal to report the cell
type printf '\\e[?1000h\\e[?1006h'; IFS= read -rsn 12 m; printf '\\e[?1000l'; printf %s "\${m:1}" > $out/mouse
press Return
wait 400
mouse 0.5 0.5
click
wait 400
press Return
wait 300
shot $out/focus.png
press super+F
until mode=full
wait 700
type echo full > $out/typed-full
press Return
wait 300
shot $out/full.png
# A fullscreen app has the GPU to itself, and a room where nothing moves is drawn about 30 times a second
wait 300
pictures 0 100000
wait 1000
pictures 0 0
press super+F
until mode=focus
press ctrl+Escape
until mode=walk
wait 2500
pictures 0 100000
wait 1000
pictures 10 35
# The patio door: shut it holds you back, open you can walk out, and it does not close on you
stand -3.6 -3 0 0
wait 100
look Open the door
hold W
wait 800
deep -3.85 -3.7
press E
wait 1500
release W
deep -7.3 -5
stand -3.6 -4.3 3.14 0
press E
wait 100
toast standing in the doorway
stand -3.6 -5.5 3.14 0
wait 100
press E
wait 900
hold W
wait 900
release W
deep -4.6 -4.4
# Nine places, and the others on the pile, running too
$(for _ in {2..9}; do echo run alacritty; done)
run alacritty -T tenth
run alacritty -T eleventh
run alacritty -T twelfth
until windows=12
until pile=3
stand 0.55 1.0 -0.42 -0.62
wait 900
shot $out/table.png
stand 0 -1 0 0
press E
wait 700
# 0 goes through the pile from the top down
press ctrl+1
press ctrl+0
until title=twelfth
press ctrl+0
until title=eleventh
# Swap it with what is on 3. It stays on the TV
press ctrl+shift+3
until active=3
until title=eleventh
until pile=3
press ctrl+1
until active=1
press ctrl+3
until title=eleventh
wait 500
# Closed: the top of the pile takes the place
type exit
press Return
until windows=11
until pile=2
until active=3
until title=twelfth
wait 500
# A client dying without cleanup frees its slot too
type kill -9 \$PPID
press Return
until windows=10
until pile=1
press ctrl+Escape
wait 700
# By hand: pick up 7, put it down on 2
stand -0.3 1.0 0 -0.915
wait 100
look Move
press M
wait 100
look Leave it here
stand -0.3 1.0 0 -0.738
wait 100
look Swap with
press E
wait 100
toast swapped places
wait 700
# A program that cannot start takes no place
run /no/such/program
wait 200
until slots=10
state
quit
S
SHELL=/bin/bash SDL_VIDEO_DRIVER=offscreen timeout 120 "$bin" --script "$out/script"  # the typed commands are for bash
check() { [[ $(cat "$out/$1" 2>/dev/null) == $2 ]] && echo "ok   $3" || { echo "FAIL $3 (got: $(cat "$out/$1" 2>&1))"; exit 1; }; }
check typed "fF1" "typed text reaches the app, including f and 1"
check typed-full "full" "typing works in fullscreen"
check mouse "\[<0;*" "mouse clicks reach the app: $(cat -v "$out/mouse")"
echo "ok   places, pile, swapping, crash recovery"
