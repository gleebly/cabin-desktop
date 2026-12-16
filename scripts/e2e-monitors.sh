#!/usr/bin/env bash
# The room opens on the primary monitor, whichever that is of three virtual ones.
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
bad=
run() { # primary, where its left top corner is
  local unit=cabin-monitors-$$-$1.scope rc=0
  printf 'wait 600\nstate\nuntil at=%s\nshot %s\nquit\n' "$2" "$out/$1.png" > "$out/$1.txt"
  TEST_PRIMARY=$1 CABIN_PRIVATE_BUS=1 CABIN_LIB=$lib CABIN_AUTH_AGENT= XDG_STATE_HOME=$out/$1 \
    DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent CABIN_ARGS="--script $out/$1.txt" \
    CABIN_KWIN_ARGS="--virtual --output-count 3 --width 1280 --height 720 --socket cabin-monitors-$$" \
    systemd-run --user --scope --quiet --collect --unit="$unit" timeout 60 dbus-run-session -- "$out/root/usr/local/bin/cabin-session" < /dev/null > "$out/$1.log" 2>&1 || rc=$?
  systemctl --user stop "$unit" 2>/dev/null || true
  local log=$out/$1/cabin/session.log
  if [[ $rc == 0 ]] && ! grep -qE 'FAILED|exited with|ERROR: Addr|runtime error' "$log"; then echo "ok   the room opens on $1 when that is the primary monitor"
  else echo "FAIL room on $1 (exit $rc)"; grep -E '^cabin|^mode|ERROR|runtime error' "$log" | head -8; bad=1; fi
}
run Virtual-0 0,0
run Virtual-1 1280,0
run Virtual-2 2560,0
[[ -z $bad ]]
