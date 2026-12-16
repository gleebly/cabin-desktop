#!/usr/bin/env bash
# What the record player knows about YouTube. Cabin runs it and reads the answers.
#
#   look LINK             the songs behind a link: list id, song id, seconds, channel, list title,
#                         for a single song where its sound is and from when on (YouTube
#                         refuses it for the first seconds), title
#                         For the songs you like it uses the YouTube login of your browser,
#                         and for nothing else.
#   search WORDS          the same for a search
#   stream ID             the same two about the sound of a song; good for a few hours
#   covers FOLDER ID...   square covers as FOLDER/ID.png; prints each id when its cover is there
set -u
export LC_ALL=C.UTF-8 LANGUAGE=

rows=$'%(playlist_id|)s\t%(id)s\t%(duration|)s\t%(channel,uploader|)s\t%(playlist_title|)s\t%(url|)s\t%(available_at|0)s\t%(title)s'
songs() {
  yt-dlp --no-warnings --ignore-errors -f bestaudio/best --flat-playlist --playlist-end "${most:-300}" --print "$rows" "$@" 2>"$err" |
    awk -F'\t' '$2 ~ /^[A-Za-z0-9_-]{11}$/ && $8 !~ /^\[(Private|Deleted) video\]$/ {print; fflush()}'
}

# The browsers that keep cookies here, the one used last first, as yt-dlp wants them named.
logins() {
  local c=${XDG_CONFIG_HOME:-$HOME/.config} a=$HOME/.var/app k
  {
    find "$HOME"/{.mozilla,.floorp,.zen,.librewolf,.waterfox} "$c"/{mozilla,floorp,zen,librewolf} \
      "$a"/*/{.mozilla,.floorp,.zen,.librewolf,.waterfox,config/mozilla} "$HOME/snap/firefox/common/.mozilla" \
      -maxdepth 3 -name 'cookies.sqlite*' -printf '%T@\tfirefox:%h\n'
    for k in chrome:google-chrome chromium:chromium brave:BraveSoftware/Brave-Browser edge:microsoft-edge vivaldi:vivaldi opera:opera; do
      find "$c/${k#*:}" "$a"/*/config/"${k#*:}" -maxdepth 2 -name Cookies -printf "%T@\t${k%%:*}:%h\n"
    done
  } 2>/dev/null | sort -rn | cut -f2- | awk '!seen[$0]++' | head -6
}
liked() {  # LM or LL; from the first browser that is signed in
  local from out
  while IFS= read -r from; do
    out=$(most=5000 songs --cookies-from-browser "$from" -- "https://www.youtube.com/playlist?list=$1")
    [[ -n $out ]] && { printf '%s\n' "$out"; return; }
    grep -qE 'resolve|unreachable|timed out' "$err" && return 1
  done < <(logins)
  return 1
}

cover() {
  local id=$1 k=1  # tmp is not local: it is needed on the way out
  [[ $id =~ ^[A-Za-z0-9_-]{11}$ ]] || return
  if [[ ! -s $folder/$id.png ]]; then
    tmp=$(mktemp -d "$folder/.new-XXXXXX") || return  # in there, so that the cover appears all at once
    trap 'rm -rf "$tmp"' EXIT  # this runs in a process of its own, which Cabin may stop
    # The large picture is not there for every song; the small one has black bars above and below.
    curl -fsS --max-time 20 -o "$tmp/in" "https://i.ytimg.com/vi/$id/maxresdefault.jpg" 2>/dev/null ||
      { k=3/4; curl -fsS --max-time 20 -o "$tmp/in" "https://i.ytimg.com/vi/$id/hqdefault.jpg" 2>/dev/null; } &&
      ffmpeg -nostdin -loglevel error -y -i "$tmp/in" -vf "crop='min(iw,ih*$k)':'min(iw,ih*$k)',scale=256:256:flags=area" -frames:v 1 "$tmp/out.png" </dev/null 2>/dev/null &&
      mv "$tmp/out.png" "$folder/$id.png"
  fi
  [[ -s $folder/$id.png ]] && echo "$id"
}

case ${1:-} in
  look)
    err=$(mktemp); trap 'rm -f "$err"' EXIT
    [[ $2 =~ ^[^?]*/(@|channel/|c/|user/)[^/?]+/?$ ]] && set -- look "${2%/}/videos"  # a channel: its videos, newest first
    likes='[?&]list=(LM|LL)([&#]|$)'
    if [[ $2 =~ $likes ]]; then
      liked "${BASH_REMATCH[1]}" && exit
      if [[ $2 != *[?\&]v=* ]]; then
        if grep -qE 'resolve|unreachable|timed out' "$err"; then printf 'error\tIs there a network connection?\n'
        else printf 'error\tSign in to YouTube in your browser, then try again.\n'; fi
        exit
      fi
    fi
    out=$(songs --yes-playlist -- "$2")
    # A song from a private list, such as "Watch later": just the song then.
    [[ -z $out && $2 == *list=* ]] && out=$(songs --no-playlist -- "$2")
    if [[ -n $out ]]; then printf '%s\n' "$out"
    else printf 'error\t%s\n' "$(grep -m1 '^ERROR' "$err" | sed -E 's/^ERROR: (\[[^]]*\] )?([A-Za-z0-9_-]{11}: )?//' | cut -c1-200)"; fi ;;
  search)
    err=$(mktemp); trap 'rm -f "$err"' EXIT
    out=$(songs -- "ytsearch20:$2")
    if [[ -n $out ]]; then printf '%s\n' "$out"
    else printf 'error\t%s\n' "$(grep -m1 '^ERROR' "$err" | sed -E 's/^ERROR: (\[[^]]*\] )?//' | cut -c1-200)"; fi ;;
  stream)
    [[ ${2:-} =~ ^[A-Za-z0-9_-]{11}$ ]] || exit 2
    yt-dlp --no-warnings --no-playlist -f bestaudio/best --print $'%(url)s\t%(available_at|0)s' -- "https://www.youtube.com/watch?v=$2" 2>/dev/null | head -1 ;;
  covers)
    folder=$2; shift 2
    mkdir -p "$folder"
    for id; do
      while (($(jobs -rp | wc -l) >= 4)); do wait -n; done
      cover "$id" &
    done
    wait ;;
esac
