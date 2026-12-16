#!/usr/bin/env bash
# Offscreen test of the record player, with stand-ins for YouTube and mpv. Nothing here
# makes a sound or touches the network.
set -eu
cd "$(dirname "$0")/.."
bin=${CABIN_BIN:-build/cabin}; tc=$PWD/build/testclient
out=$PWD/build/e2e-music; rm -rf "$out"; mkdir -p "$out/bin" "$out/home"
cat > "$out/bin/mpv" <<S
#!/usr/bin/env python3
import json, re, socket, sys
fd = int(re.search(r"fd://(\d+)", " ".join(sys.argv)).group(1))
refused = False
s, log, n = socket.socket(fileno=fd), open("$out/mpv", "a", buffering=1), 0
def tell(**m): s.sendall((json.dumps(m) + "\n").encode())
for line in s.makefile():
    c = json.loads(line)
    a, r = c["command"], c.get("request_id", 0)
    if a[0] == "loadfile":
        n += 1
        log.write("play " + a[1] + "\n")
        tell(data={"playlist_entry_id": n}, request_id=r, error="success")
        tell(event="start-file", playlist_entry_id=n)
        first = "one____" in a[1] and not refused  # YouTube says no to a good song now and then
        refused = refused or first
        if first or "brokensong" in a[1] or "stale" in a[1]:
            tell(event="end-file", reason="error", playlist_entry_id=n, file_error="loading failed")
            continue
        tell(event="property-change", id=2, name="duration", data=200.0)
        tell(event="property-change", id=1, name="time-pos", data=.5)
    elif a[0] == "seek":
        log.write("seek %d\n" % a[1])
        if a[1] > 190: tell(event="end-file", reason="eof", playlist_entry_id=n)
        else: tell(event="property-change", id=1, name="time-pos", data=a[1])
    elif a[0] == "set_property":
        log.write("%s %s\n" % (a[1], a[2]))
S
cat > "$out/bin/yt-dlp" <<S
#!/usr/bin/env bash
link="\${@: -1}"
echo "\$link" >> $out/asked
echo "\$*" >> $out/args
row() { printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "\$@"; }
case "\$* " in
  *"--cookies-from-browser firefox:$out/me/.floorp/b.mine "*"list=LM "*)
    sleep .3
    ids="heart1_____ heart2_____ heart3_____"; [[ -e $out/newlike ]] && ids="heart0_____ \$ids"
    for id in \$ids; do row LM "\$id" 100 "The Band" "Liked Music" "https://www.youtube.com/watch?v=\$id" 0 "Love \$id"; done ;;
  *"list=LM "*) echo "ERROR: [youtube:tab] LM: The playlist does not exist." >&2; exit 1 ;;
  *"playlist?list=PLroadtrip"*)
    sleep .4
    for k in one two three brokensong four; do id=\$k; while ((\${#id} < 11)); do id+=_; done
      row PLroadtrip "\$id" 200 "The Band" "Road trip" "https://www.youtube.com/watch?v=\$id" 0 "Song \$k \"live\""; done
    row PLroadtrip hidden_____ 1 "" "Road trip" "" 0 "[Private video]" ;;
  *youtu.be/single_____*) row "" single_____ 61 "Solo" "" https://sound.test/single 0 'Only one' ;;
  *youtu.be/gone_______*) echo "ERROR: [youtube] gone_______: This video is unavailable" >&2; exit 1 ;;
  *ytsearch*) row words found______ 90 "Finder" words "https://www.youtube.com/watch?v=found______" 0 "Found it" ;;
  *watch?v=two________*) printf 'https://sound.test/two\t0\n' ;;
  *watch?v=three______*) printf 'https://sound.test/stale\t0\n' ;;
esac
S
printf '#!/bin/sh\nexit 22\n' > "$out/bin/curl"
chmod +x "$out/bin/"*
# A home with two browsers: the one used last is not signed in to YouTube.
mkdir -p "$out/me/.mozilla/firefox/a.other" "$out/me/.floorp/b.mine"
touch "$out/me/.mozilla/firefox/a.other/cookies.sqlite"
touch -d '1 hour ago' "$out/me/.floorp/b.mine/cookies.sqlite"
look() { HOME=$1 XDG_CONFIG_HOME=$1/.config PATH=$out/bin:$PATH scripts/music.sh look "$2"; }
same() { if [[ $1 == "$2" ]]; then echo "ok   $3"; else echo "FAIL $3: $1"; exit 1; fi; }
same "$(look "$out/me" 'https://www.youtube.com/playlist?list=LM' | wc -l)" 3 "liked songs come from the browser that is signed in"
[[ $(look "$out/nobody" 'https://www.youtube.com/playlist?list=LM') == error*"ign in"* ]] && echo "ok   without a login it says so" || { echo "FAIL no login"; exit 1; }
grep -q -- --cookies "$out/args" && same "$(look "$out/me" 'https://www.youtube.com/playlist?list=PLroadtrip' | wc -l; grep -c 'cookies.*PLroadtrip' "$out/args")" $'5\n0' "other links do not use the login"
: > "$out/asked"
cat > "$out/script" <<S
wait 800
run env SDL_VIDEO_DRIVER=wayland $tc $out/app copy https://youtu.be/single_____ paste
until windows=1
wait 500
press 1
wait 900
press C
wait 300
press ctrl+Escape
wait 700
# The player offers the link that was copied
stand 1.5 2.4 3.14159 -0.6
wait 200
look Records and YouTube
press E
wait 500
state
shot $out/offer.png
press Return
until song=single_____
until music=playing
# A link from the clipboard that does not work, then a playlist
type https://youtu.be/gone_______
press Return
wait 700
shot $out/broken.png
press Escape
type https://www.youtube.com/playlist?list=PLroadtrip
press Return
until song=one________
until player=songs
until records=2
until music=playing
until song=one________
wait 500
shot $out/songs.png
# On to the next when it ends; a stale address is asked for again; a broken song is skipped
point 1090 430
click
until song=two________
wait 500
press Right
until song=three______
until music=playing
wait 500
press Right
until song=four_______
until music=playing
press Space
until music=paused
press Space
until music=playing
# Louder, with the mouse
point 1040 618
click
# Search
type words
until player=found
shot $out/found.png
press Return
until song=found______
until records=2
press Escape
press Escape
until player=closed
# The wall: a record plays from where it stands, and can be taken away
stand 2.74 2.2 3.14159 0.02
wait 300
look Play Road trip (5 songs)
press E
until song=one________
wait 300
look Pause
shot $out/wall.png
press MediaPlayPause
until music=paused
press MediaPlayPause
until music=playing
press MediaTrackNext
until song=two________
press X
wait 200
press Down
press Return
until records=1
# Search by name, from anywhere
press super
type only one
found Play Only one
press Return
until song=single_____
# Ctrl+V anywhere a panel takes text
press super
press ctrl+V
wait 300
found Play this link on the record player
press Escape
# The songs you like: always mixed, and what you liked since is there too
press super
type liked songs
found Play my liked songs
press Return
until records=2
until music=playing
stand 1.5 2.4 3.14159 -0.6
wait 200
press E
until player=records
shot $out/liked.png
press Tab
until player=songs
wait 300
shot $out/likedsongs.png
press Escape
press super
type only one
press Return
until song=single_____
run touch $out/newlike
press super
type liked songs
found Play Liked songs
press Return
wait 1500
quit
S
unit=cabin-music-e2e-$$.scope
trap 'systemctl --user stop "$unit" 2>/dev/null || true' EXIT
export HOME=$out/me SDL_VIDEO_DRIVER=offscreen CABIN_PRIVATE_BUS=1 CABIN_SESSION=1 CABIN_AUTH_AGENT= XDG_CONFIG_HOME=$out/home XDG_CACHE_HOME=$out/home/cache PATH=$out/bin:$PATH
systemd-run --user --scope --quiet --collect --unit="$unit" timeout 100 dbus-run-session -- "$bin" --window 1600x900 --script "$out/script" > "$out/log" 2>&1 < /dev/null && rc=0 || rc=$?
if [[ $rc != 0 ]] || grep -qE 'ERROR: Addr|runtime error' "$out/log"; then echo "FAIL script (exit $rc)"; grep -E '^cabin|^mode|ERROR|runtime error' "$out/log" | tail; exit 1; fi
has() { if grep -qxF -- "$2" "$out/$1"; then echo "ok   $3"; else echo "FAIL $3; $1 has:"; cat "$out/$1"; exit 1; fi; }
echo "ok   links, playlists, search and the wall"
has mpv "play https://sound.test/single" "a link is played without asking YouTube twice"
has mpv "play https://sound.test/two" "the next song was found in time"
has mpv "play https://www.youtube.com/watch?v=three______" "an address that went stale is asked for again"
same "$(grep -c 'play .*brokensong_' "$out/mpv")" 1 "a song known to be broken is not tried twice"
has mpv "pause True" "pause"
has mpv "volume 97" "volume"
sleep .5
if pgrep -f "$out/bin/mpv" > /dev/null; then echo "FAIL mpv outlived Cabin"; exit 1; else echo "ok   the music stops with Cabin"; fi
has home/cabin/records "volume	97" "the volume is remembered"
has home/cabin/records "song	single_____	61	Solo	Only one" "records are kept"
has home/cabin/records "record	LM	https://www.youtube.com/playlist?list=LM	Liked songs" "liked songs are a record"
has home/cabin/records "song	heart0_____	100	The Band	Love heart0_____" "and grow with what you like"
if grep -qx shuffle "$out/home/cabin/records"; then echo "FAIL mixing liked songs changed the shuffle setting"; exit 1; else echo "ok   other records keep their order"; fi
if grep -q "Road trip" "$out/home/cabin/records"; then echo "FAIL a removed record came back"; exit 1; else echo "ok   a removed record is gone"; fi
