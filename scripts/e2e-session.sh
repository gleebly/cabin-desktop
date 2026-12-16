#!/usr/bin/env bash
# Runs the installed layout as a login session inside KWin with a virtual screen.
# Isolated on purpose: a private session bus, no system bus, power actions only logged.
set -eu
cd "$(dirname "$0")/.."
out=$PWD/build/e2e-session; rm -rf "$out"; mkdir -p "$out/run"; chmod 700 "$out/run"
make -s install DESTDIR="$out/root" >/dev/null
[[ -z ${CABIN_BIN:-} ]] || cp "$CABIN_BIN" "$out/root/usr/local/lib/cabin/bin/cabin"
tc=$PWD/build/testclient
cat > "$out/agent" <<S
#!/bin/sh
# Stand-in for the password prompt: waits for its cue, then opens a window.
while [ ! -e $out/ask ]; do sleep 0.1; done
exec env SDL_VIDEO_DRIVER=wayland $tc $out/agent.log
S
# An app with unsaved work: ignores the close request.
cat > "$out/stubborn" <<S
#!/bin/sh
trap '' TERM
exec env SDL_VIDEO_DRIVER=wayland $tc $out/stubborn.log stubborn
S
chmod +x "$out/agent" "$out/stubborn"
cat > "$out/script" <<S
wait 500
stand -3.9 2.6 3.14 -0.05
wait 300
shot $out/door.png
# Notifications
sh notify-send "Backup finished" "All <b>42</b> files &amp; folders" &
wait 400
toast Backup finished: All 42 files & folders
# A password prompt goes on the TV even when all places are taken
run $out/stubborn
until windows=1
$(for k in {1..5}; do echo "run $tc $out/more$k"; done)
run $tc $out/a
run $tc $out/b
run $tc $out/c
run $tc $out/d
until windows=10
stand 0 -1 0 0
press E
wait 800
sh touch $out/ask
wait 1500
type pw
wait 300
shot $out/prompt.png
sh pkill -f '$out/agent.log'
wait 500
type x
wait 300
press ctrl+Escape
wait 600
# Logging out is refused while an app keeps its window open
stand -3.9 2.6 3.14 -0.05
press E
wait 200
shot $out/menu.png
press Down
press Down
press Down
press Down
press Return
wait 9000
toast is still open
until slots=1
press E
press Up
press Return
S
export CABIN_PRIVATE_BUS=1 CABIN_LIB=$out/root/usr/local/lib/cabin CABIN_AUTH_AGENT=$out/agent XDG_STATE_HOME=$out/state \
  DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent CABIN_ARGS="--script $out/script" \
  CABIN_KWIN_ARGS="--virtual --width 1920 --height 1080 --socket cabin-e2e-$$"
unit=cabin-e2e-$$.scope
trap 'systemctl --user stop "$unit" 2>/dev/null || true' EXIT
systemd-run --user --scope --quiet --collect --unit="$unit" timeout 90 dbus-run-session -- "$out/root/usr/local/bin/cabin-session" < /dev/null > "$out/outer.log" 2>&1 && rc=0 || rc=$?
log=$out/state/cabin/session.log
check() { if eval "$1"; then echo "ok   $2"; else echo "FAIL $2 (exit $rc)"; grep -E 'cabin|ERROR|runtime error' "$log" | tail -15; exit 1; fi; }
check '[[ $rc == 0 ]] && ! grep -qE "FAILED|exited with|ERROR: Addr|runtime error" $log' "session starts, runs and ends cleanly without Plasma"
check 'grep -q "keyboard layout from the host" $log' "keyboard layout comes from KWin"
check 'grep -qx "text p" $out/agent.log' "password prompt gets the keyboard, with all slots full"
check 'grep -qx "text x" $out/d' "keyboard returns to the app afterwards"
check '! pgrep -f $out/stubborn.log >/dev/null' "nothing is left running after a forced exit"
check 'grep -q "not doing: systemctl reboot" $log' "leaving waits for open apps, then can be forced"
