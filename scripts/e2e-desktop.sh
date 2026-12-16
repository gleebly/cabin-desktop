#!/usr/bin/env bash
# Offscreen test of the desktop features: search, live shelf, tray, media keys, Bazaar.
# Needs alacritty. Nothing here touches the real system or session.
set -eu
cd "$(dirname "$0")/.."
bin=${CABIN_BIN:-build/cabin}; tc=$PWD/build/testclient
out=$PWD/build/e2e-desktop; rm -rf "$out"; mkdir -p "$out/data/applications" "$out/bin"
# The Bazaar runs against stand-ins that only record what they were asked to do.
cat > "$out/bin/sudo" <<S
#!/bin/sh
echo "\$*" >> $out/sudo.log
S
cat > "$out/bin/pacman" <<S
#!/bin/sh
case "\$1" in
  -Ss) printf 'extra/other 1-1\n    Mentions gadget here\nextra/gadget 2-1\n    A gadget\ncachyos/gadget 2-1\n    A gadget\n' ;;
  -Qq) [ "\$3" = gadget ] ;;
esac
S
chmod +x "$out/bin/"*
cat > "$out/script" <<S
# Installing an app puts it on the shelf while we run
sh printf '[Desktop Entry]\nType=Application\nName=Zebra Painter\nExec=env SDL_VIDEO_DRIVER=wayland $tc $out/zebra paste\nCategories=Graphics;\n' > $out/data/applications/zebra.desktop
wait 2500
toast New on the shelf: Zebra Painter
# Tap Super, type, Enter: the app opens and you are at the TV
press super
wait 100
type zeb
found Zebra Painter
shot $out/search.png
press Return
until windows=1
until mode=focus
wait 1200
type z
wait 200
# Searching takes the keyboard from the app and gives it back
press super
type qqq
press Escape
type y
wait 200
# Middle-click paste between apps
run env SDL_VIDEO_DRIVER=wayland $tc $out/second copy selected-text
until windows=2
wait 1200
type c
wait 400
press super
type zebra
found Switch to Zebra Painter
press Return
until active=1
wait 500
type v
wait 500
press ctrl+Escape
wait 600
# Tray: shown on the TV bench, opened with E, menu with X
sh build/fakeservices $out/services > $out/services.err 2>&1 &
wait 1500
stand 0.84 -2.2 0 -0.637
wait 300
look Chatterbox
shot $out/tray.png
press E
wait 300
press X
wait 500
shot $out/traymenu.png
press Down
press Return
wait 300
press MediaPlayPause
press MediaTrackNext
wait 400
press /
type chat
found Chatterbox
press Escape
press X
wait 400
press Up
press Return
wait 600
press /
type chat
wait 100
found Bazaar: install "chat"
press Escape
# Bazaar, started from search
press super
type gadget
found Bazaar: install "gadget"
press Return
until windows=3
wait 1500
type 1
press Return
wait 700
type :remove
press Return
wait 300
type gadget
press Return
wait 600
shot $out/bazaar.png
quit
S
unit=cabin-desktop-e2e-$$.scope
trap 'systemctl --user stop "$unit" 2>/dev/null || true' EXIT
export SDL_VIDEO_DRIVER=offscreen CABIN_PRIVATE_BUS=1 CABIN_SESSION=1 CABIN_AUTH_AGENT= XDG_DATA_HOME=$out/data PATH=$out/bin:$PATH
systemd-run --user --scope --quiet --collect --unit="$unit" timeout 100 dbus-run-session -- "$bin" --window 1600x900 --script "$out/script" > "$out/log" 2>&1 < /dev/null && rc=0 || rc=$?
if [[ $rc != 0 ]] || grep -qE 'ERROR: Addr|runtime error' "$out/log"; then echo "FAIL script (exit $rc)"; grep -E '^cabin|ERROR|runtime error' "$out/log" | tail; cat "$out/services.err" 2>/dev/null; exit 1; fi
has() { if grep -qxF -- "$2" "$out/$1"; then echo "ok   $3"; else echo "FAIL $3; $1 has:"; cat "$out/$1"; exit 1; fi; }
hasnt() { if grep -qxF -- "$2" "$out/$1"; then echo "FAIL $3"; exit 1; else echo "ok   $3"; fi; }
echo "ok   a newly installed app appears on the shelf and in search"
has zebra "text z" "search starts an app and hands it the keyboard"
hasnt zebra "text q" "typing in search does not reach the app"
has zebra "text y" "the app gets the keyboard back"
has zebra "primary selected-text" "middle-click paste between apps"
has services "Activate" "tray icon opens its app"
has services "Event 3" "tray menu entry in a submenu works"
has services "bye" "quitting from the tray menu works, and the icon goes away"
has services "PlayPause" "play/pause key reaches the player"
has services "Next" "next-track key reaches the player"
has sudo.log "pacman -S --needed -- gadget" "Bazaar installs the best match"
has sudo.log "pacman -Rs -- gadget" "Bazaar removes a package"
