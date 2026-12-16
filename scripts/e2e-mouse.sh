#!/usr/bin/env bash
# Looking around with real pointer events, sent through a KWin with a virtual screen:
# a tablet that reports positions (virtual machines) and an ordinary mouse.
# Isolated like e2e-session.sh.
set -eu
cd "$(dirname "$0")/.."
out=$PWD/build/e2e-mouse; rm -rf "$out"; mkdir -p "$out"
make -s install DESTDIR="$out/root" >/dev/null
[[ -z ${CABIN_BIN:-} ]] || cp "$CABIN_BIN" "$out/root/usr/local/lib/cabin/bin/cabin"
sock=cabin-mouse-$$
m="sh WAYLAND_DISPLAY=$sock $PWD/build/fakemouse"
run() { # name, script on stdin
  cat > "$out/$1.txt"; echo quit >> "$out/$1.txt"
  local unit=cabin-mouse-$$-$1.scope rc=0
  KWIN_WAYLAND_NO_PERMISSION_CHECKS=1 CABIN_PRIVATE_BUS=1 CABIN_LIB=$out/root/usr/local/lib/cabin CABIN_AUTH_AGENT= XDG_STATE_HOME=$out/$1 \
    DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent CABIN_ARGS="--script $out/$1.txt" \
    CABIN_KWIN_ARGS="--virtual --width 1920 --height 1080 --socket $sock" \
    systemd-run --user --scope --quiet --collect --unit="$unit" timeout 60 dbus-run-session -- "$out/root/usr/local/bin/cabin-session" < /dev/null > "$out/$1.log" 2>&1 || rc=$?
  systemctl --user stop "$unit" 2>/dev/null || true
  local log=$out/$1/cabin/session.log
  if [[ $rc == 0 ]] && ! grep -qE 'FAILED|exited with|ERROR: Addr|runtime error|fakemouse' "$log"; then echo "ok   $2"
  else echo "FAIL $2 (exit $rc)"; grep -E '^cabin|fakemouse|ERROR|runtime error' "$log" | head -8; bad=1; fi
}
bad=
run tablet "a tablet-style pointer (virtual machine) looks around" <<S
wait 800
stand -3.9 2.6 0 0
$m abs 900 540 abs 910 540 abs 920 540 abs 930 540 abs 1000 540 abs 1100 540 abs 1200 540 &
wait 900
yaw 0.8 1.3
# Escape must not free the pointer in a login session
press Escape
$m abs 1190 540 abs 1100 540 abs 900 540 abs 700 540 &
wait 600
yaw -1.1 -0.5
S
run edge "a tablet resting at the edge, or leaving and coming back elsewhere, does not turn" <<S
wait 800
stand -3.9 2.6 0 0
$m abs 1500 540 abs 1510 540 abs 1520 540 abs 1530 540 abs 1540 540 abs 1800 540 abs 1919 540 wait 1800 abs 5 540 abs 8 540 wait 1000 &
wait 800
yaw 1.2 1.7
wait 900
yaw 1.2 1.7
wait 900
yaw 1.2 1.7
S
run mouse "an ordinary mouse turns further than the screen is wide" <<S
wait 800
stand -3.9 2.6 0 0
$m $(for _ in $(seq 40); do printf 'rel 100 0 '; done) &
wait 1500
yaw 7 10
S
run switch "changing from mouse to tablet while running works" <<S
wait 800
stand -3.9 2.6 0 0
$m rel 5 0 rel 5 0 rel 5 0 rel 100 0 &
wait 2800
yaw 0.1 1
stand -3.9 2.6 0 0
$m abs 900 540 abs 910 540 abs 920 540 abs 930 540 abs 1000 540 abs 1100 540 abs 1200 540 &
wait 900
yaw 0.8 1.3
S
run keys "arrow keys look around with no pointer at all" <<S
wait 500
stand -3.9 2.6 0 0
hold Right
wait 800
release Right
yaw 1 2.2
hold Left
wait 800
release Left
yaw -0.6 0.6
S
run game "a game that captures the pointer can be steered with a tablet" <<S
run env SDL_VIDEO_DRIVER=wayland $PWD/build/testclient $out/game.log lock
until windows=1
stand 0 -1 0 0
press E
wait 900
until locked=1
$m abs 900 540 abs 910 540 abs 920 540 abs 930 540 abs 1000 540 abs 1919 540 wait 1500 &
wait 1500
S
sum=$(awk '$1 == "rel" { n += $2 } END { print int(n) }' "$out/game.log")  # 1019 across the screen, more from the edge
if ((sum > 1300)); then echo "ok   the game sees that movement, and more at the edge ($sum)"; else echo "FAIL game movement: $sum"; bad=1; fi
[[ -z $bad ]]
