#!/usr/bin/env bash
# Three virtual monitors: the room opens on the primary one and continues on the others,
# apps can be put on those, and the mouse moves across all three.
# Isolated like e2e-session.sh.
set -eu
cd "$(dirname "$0")/.."
command -v kscreen-doctor >/dev/null || { echo "skip monitors: needs kscreen-doctor (libkscreen)"; exit 0; }
out=$PWD/build/e2e-monitors; rm -rf "$out"; mkdir -p "$out"
make -s install DESTDIR="$out/root" >/dev/null
lib=$out/root/usr/local/lib/cabin
[[ -z ${CABIN_BIN:-} ]] || cp "$CABIN_BIN" "$lib/bin/cabin"
mv "$lib/bin/cabin" "$lib/bin/cabin.real"
cat > "$lib/bin/cabin" <<'S'
#!/bin/sh
# Chooses the primary monitor first, as System Settings would have. A new virtual KWin
# counts priorities from 0, so make each one primary in turn, ending with the one we want.
for name in Virtual-0 Virtual-1 Virtual-2 "$TEST_PRIMARY"; do
  kscreen-doctor "output.$name.priority.1"
done
exec "$0.real" "$@"
S
chmod +x "$lib/bin/cabin"
sock=cabin-monitors-$$
m="sh WAYLAND_DISPLAY=$sock $PWD/build/fakemouse"
tc=$PWD/build/testclient
bad=
run() { # name, primary, what it shows; script on stdin
  local unit=cabin-monitors-$$-$1.scope rc=0
  cat > "$out/$1.txt"; echo quit >> "$out/$1.txt"
  TEST_PRIMARY=$2 KWIN_WAYLAND_NO_PERMISSION_CHECKS=1 CABIN_PRIVATE_BUS=1 CABIN_LIB=$lib CABIN_AUTH_AGENT= XDG_STATE_HOME=$out/$1 \
    DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent CABIN_ARGS="--script $out/$1.txt" \
    CABIN_KWIN_ARGS="--virtual --output-count 3 --width 1280 --height 720 --socket $sock" \
    systemd-run --user --scope --quiet --collect --unit="$unit" timeout 90 dbus-run-session -- "$out/root/usr/local/bin/cabin-session" < /dev/null > "$out/$1.log" 2>&1 || rc=$?
  systemctl --user stop "$unit" 2>/dev/null || true
  local log=$out/$1/cabin/session.log
  if [[ $rc == 0 ]] && ! grep -qE 'FAILED|exited with|ERROR: Addr|runtime error|fakemouse' "$log"; then echo "ok   $3"
  else echo "FAIL $3 (exit $rc)"; grep -E '^cabin|^mode|fakemouse|ERROR|runtime error' "$log" | head -8; bad=1; fi
}
has() { if grep -qxE -- "$2" "$out/$1"; then echo "ok   $3"; else echo "FAIL $3; $1 has:"; cat "$out/$1"; bad=1; fi; }
hasnt() { if grep -qxE -- "$2" "$out/$1"; then echo "FAIL $3"; bad=1; else echo "ok   $3"; fi; }

run left Virtual-0 "the room opens on the left monitor when that is the primary one" <<< "until at=0,0"
run right Virtual-2 "and on the right one" <<< "until at=2560,0"
run walk Virtual-1 "looking around works with the pointer on any monitor" <<S
until at=1280,0
wait 800
stand -3.9 2.6 0 0
$m $(for _ in $(seq 20); do printf 'rel 100 0 '; done) &
wait 900
yaw 3 5
shot $out/room.png
# Use the TV, take the pointer to the left monitor, and stand up there
stand 0 -1 0 0
run env SDL_VIDEO_DRIVER=wayland $tc $out/idle.log
until windows=1
press E
wait 900
$m abs 300 300 abs 310 300 &
wait 400
press ctrl+Escape
wait 700
stand -3.9 2.6 0 0
$m $(for _ in $(seq 20); do printf 'rel 100 0 '; done) &
wait 900
yaw 3 5
S
run apps Virtual-1 "apps go to the side monitors and come back" <<S
run env SDL_VIDEO_DRIVER=wayland $tc $out/one.log
until windows=1
run env SDL_VIDEO_DRIVER=x11 $tc $out/two.log
until windows=2
run env SDL_VIDEO_DRIVER=wayland $tc $out/three.log
until windows=3
stand 0 -1 0 0
press E
wait 900
press ctrl+1
press super+Left
until left=1
press ctrl+2
press super+Right
until right=2
press ctrl+3
until active=3
wait 900
type a
wait 200
shot $out/apps.png
# Passing over an app does not take the keyboard, a click does. Twice, as the test app
# ignores the one that focuses it
$m abs 320 180 abs 330 180 wait 200 &
wait 500
type b
wait 200
$m abs 320 180 click wait 300 click wait 100 &
wait 800
until keys=-1
type c
wait 200
$m abs 3200 540 abs 3200 541 click wait 300 click wait 100 &
wait 800
until keys=1
type d
wait 200
# Walking leaves them where they are
press ctrl+Escape
wait 700
until left=1
until right=2
shot $out/walk-apps.png
# Unplug the left monitor, and plug it in again
sh WAYLAND_DISPLAY=$sock kscreen-doctor output.Virtual-0.disable
until left=0
until windows=3
wait 1500
shot $out/unplugged.png
sh WAYLAND_DISPLAY=$sock kscreen-doctor output.Virtual-0.enable output.Virtual-0.position.0,0 output.Virtual-1.position.1280,0 output.Virtual-2.position.2560,0
wait 2500
until right=2
until at=1280,0
press ctrl+1
press E
wait 900
press super+Left
until left=1
S
has three.log "text a" "the app on the TV is typed in"
has three.log "text b" "also while the pointer passes over another monitor"
hasnt one.log "text b" "which the app there does not see"
has one.log "button 1 320 180" "a click lands where the pointer is, on the left"
has one.log "text c" "and takes the keyboard there"
has two.log "button 1 640 54[01]" "an X11 app on the right gets clicks too"
has two.log "text d" "and the keyboard"
[[ -z $bad ]]
