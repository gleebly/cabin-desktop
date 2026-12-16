#!/usr/bin/env bash
# What the Bazaar panel knows and does: pacman, paru (AUR) and Flatpak behind one set
# of commands. Cabin runs it and reads the answers; nothing here runs as root, and
# sudo asks for the password itself (Cabin shows that question in the panel).
#
#   popular | installed | updates | search WORDS   rows: source, package, version, installed, title, description
#   info SOURCE PACKAGE                            lines: key, value
#   install SOURCE PACKAGE | remove SOURCE PACKAGE | update
set -u
export LC_ALL=C.UTF-8 LANGUAGE=
have() { command -v "$1" >/dev/null; }

popular='firefox Firefox
chromium Chromium
thunderbird Thunderbird
libreoffice-fresh LibreOffice
discord Discord
telegram-desktop Telegram
signal-desktop Signal
steam Steam
lutris Lutris
prismlauncher Prism Launcher
vlc VLC
mpv mpv
obs-studio OBS Studio
kdenlive Kdenlive
audacity Audacity
gimp GIMP
krita Krita
inkscape Inkscape
blender Blender
code Code
neovim Neovim
obsidian Obsidian
qbittorrent qBittorrent
keepassxc KeePassXC'

# Reads "Name : value" blocks from pacman -Si or -Qi, prints rows. $1: file with installed names.
blocks() {
  awk -v inst="$1" '
    BEGIN { while ((getline n < inst) > 0) have[n] = 1 }
    /^Name  / { n = $3 }
    /^Version  / { v = $3 }
    /^Description  / { sub(/^[^:]*: /, ""); if (!seen[n]++) print "pacman\t" n "\t" v "\t" (n in have ? 1 : 0) "\t\t" $0 }'
}

search() {
  local words escaped=() w
  read -ra words <<<"$1"
  # pacman takes patterns; people type names such as "c++"
  for w in "${words[@]}"; do escaped+=("$(sed 's/[][\\.*^$+?(){}|]/\\&/g' <<<"$w")"); done
  ((${#escaped[@]})) || return
  pacman -Ss -- "${escaped[@]}" 2>/dev/null | awk '/^[^ ]/ {split($1,a,"/"); n=a[2]; v=$2; i=/\[installed/?1:0; next} {sub(/^ +/,""); print "pacman\t" n "\t" v "\t" i "\t\t" $0}'
  have paru && paru -Ssa -- "$1" 2>/dev/null | awk '/^[^ ]/ {split($1,a,"/"); n=a[2]; v=$2; i=/\[[Ii]nstalled/?1:0; next} {sub(/^ +/,""); print "aur\t" n "\t" v "\t" i "\t\t" $0}'
  have flatpak && flatpak search --columns=application,version,name,description -- "$1" 2>/dev/null |
    MINE=$(flatpak list --app --columns=application 2>/dev/null) awk -F'\t' 'BEGIN {n = split(ENVIRON["MINE"], l, "\n"); for (i = 1; i <= n; i++) mine[l[i]] = 1}
      $1 ~ /\./ {print "flatpak\t" $1 "\t" $2 "\t" ($1 in mine ? 1 : 0) "\t" $3 "\t" $4}'
}

# Flatpak keeps apps for the whole system and for you alone, each with remotes of its
# own. One name may be in both, and flatpak then asks which is meant, so always say.
flatpak_from() { # app: sets scope, remote and about to where it comes from; Flathub first, then the system's
  local options
  while IFS=$'\t' read -r remote options; do
    [[ ,$options, == *,user,* ]] && scope=--user || scope=--system
    about=$(flatpak remote-info "$scope" "$remote" -- "$1" 2>/dev/null </dev/null) && return
  done < <(flatpak remotes --columns=name,options 2>/dev/null | awk -F'\t' '{print ($1 == "flathub" ? 0 : 2) + ($2 ~ /(^|,)user(,|$)/) "\t" $0}' | sort -s -n -k1,1 | cut -f2-)
  scope='' remote='' about=''
  return 1
}
flatpak_do() { # scope, command...: root only for what belongs to the system
  if [[ $1 == --user ]]; then flatpak "$2" "$1" "${@:3}"; else sudo flatpak "$2" "$1" "${@:3}"; fi
}

# Exact matches first, then names starting with the query, then the rest; within each,
# programs before libraries and add-ons. CachyOS carries many packages in several
# repos; pacman picks the repo, so list them once.
rank() {
  Q=${1,,} awk -F'\t' -v OFS='\t' -v list="$popular" -v programs="$(ls /usr/share/swcatalog/icons/*/64x64 2>/dev/null | sed -n 's/_.*//p' | sort -u)" '
    BEGIN {q = ENVIRON["Q"]  # -v would take a backslash in it for the start of an escape
           n = split(list, l, "\n"); for (i = 1; i <= n; i++) {p = index(l[i], " "); title[substr(l[i], 1, p - 1)] = substr(l[i], p + 1)}
           n = split(programs, l, "\n"); for (i = 1; i <= n; i++) program[l[i]] = 1}
    !seen[$1 FS $2]++ {
      if ($5 == "") $5 = title[$2]
      n = tolower($2); t = tolower($5)
      r = n==q || t==q ? 0 : index(n,q)==1 || index(t,q)==1 ? 1 : index(n,q) ? 4 : index(tolower($6),q) ? 6 : 9
      print r + ($2 in title ? -3 : $2 in program || $1 == "flatpak" ? 1 : 2) "\t" $0
    }' | sort -s -n -k1,1 | cut -f2- | head -n 80
}

info() { # source, package
  local app scope remote about
  if [[ $1 == flatpak ]]; then
    flatpak_from "$2"
    awk -F': +' '/^ *Version:/ {print "version\t" $2} /^ *License:/ {print "licence\t" $2} /^ *Download/ {print "download\t" $2} /^ *Installed/ {print "size\t" $2}' <<<"$about"
    flatpak info -- "$2" >/dev/null 2>&1 && printf 'installed\t1\napp\t%s.desktop\n' "$2"
    return 0
  fi
  case $1 in
    aur) paru -Sia -- "$2" 2>/dev/null ;;
    *) pacman -Si -- "$2" 2>/dev/null || pacman -Qi -- "$2" 2>/dev/null ;;
  esac | awk '/^Version  / && !v++ {print "version\t" $3} /^URL  / && !u++ {print "url\t" $3} /^Licenses  / && !l++ {sub(/^[^:]*: /,""); print "licence\t" $0}
    /^Download Size  / && !d++ {sub(/^[^:]*: /,""); print "download\t" $0} /^Installed Size  / && !s++ {sub(/^[^:]*: /,""); print "size\t" $0} /^Description  / && !e++ {sub(/^[^:]*: /,""); print "about\t" $0}'
  if pacman -Qq -- "$2" >/dev/null 2>&1; then
    printf 'installed\t1\n'
    pacman -Rsp --print-format '%n' -- "$2" 2>/dev/null | grep -vxF -- "$2" | paste -sd ' ' | sed "s/^/also\t/"
    app=$(pacman -Qlq -- "$2" 2>/dev/null | grep -m1 '/usr/share/applications/[^/]*\.desktop$') && printf 'app\t%s\n' "${app##*/}"
  elif [[ $1 == pacman ]]; then
    pacman -Sp --print-format '%n' -- "$2" 2>/dev/null | grep -vxF -- "$2" | paste -sd ' ' | sed "s/^/also\t/"
  fi
  return 0
}

case ${1:-} in
  popular)
    all=$(mktemp); trap 'rm -f "$all"' EXIT; pacman -Qq > "$all"
    # shellcheck disable=SC2046
    pacman -Si $(cut -d' ' -f1 <<<"$popular") 2>/dev/null | blocks "$all" |  # then back into the order above
      awk -F'\t' -v OFS='\t' -v list="$popular" 'BEGIN {n = split(list, l, "\n"); for (i = 1; i <= n; i++) {p = index(l[i], " "); k[i] = substr(l[i], 1, p - 1); t[k[i]] = substr(l[i], p + 1)}}
        {$5 = t[$2]; row[$2] = $0} END {for (i = 1; i <= n; i++) if (k[i] in row) print row[k[i]]}' ;;
  installed) # programs with a menu entry, and what you installed from Flatpak
    all=$(mktemp); trap 'rm -f "$all"' EXIT; pacman -Qq > "$all"
    mapfile -t owners < <(pacman -Qqo /usr/share/applications/*.desktop 2>/dev/null | sort -u)
    ((${#owners[@]})) && pacman -Qi -- "${owners[@]}" 2>/dev/null | blocks "$all"  # with no names it would list every package
    have flatpak && flatpak list --app --columns=application,version,name,description 2>/dev/null | awk -F'\t' '$1 ~ /\./ {print "flatpak\t" $1 "\t" $2 "\t1\t" $3 "\t" $4}' ;;
  updates)
    { if have checkupdates; then checkupdates 2>/dev/null; else pacman -Qu 2>/dev/null; fi
      have paru && paru -Qua 2>/dev/null | sed 's/^/aur /'; } |
      awk '{s = "pacman"; if ($1 == "aur") {s = "aur"; $1 = ""; $0 = $0; $1 = $1} print s "\t" $1 "\t" $4 "\t1\t\t" $2 "  →  " $4}'
    have flatpak && flatpak remote-ls --updates --columns=application,version,name 2>/dev/null | awk -F'\t' '$1 ~ /\./ {print "flatpak\t" $1 "\t" $2 "\t1\t" $3 "\tNew version " $2}' ;;
  search) search "${2:?}" | rank "$2" ;;
  info) info "${2:?}" "${3:?}" ;;
  install)
    case ${2:?} in
      pacman) sudo pacman -S --needed --noconfirm -- "${3:?}" ;;
      aur) paru -S --needed --noconfirm --skipreview -- "${3:?}" ;;
      flatpak)
        flatpak_from "${3:?}" || { echo "error: no Flatpak remote has $3" >&2; exit 1; }
        flatpak_do "$scope" install -y --noninteractive "$remote" -- "$3" ;;
    esac ;;
  remove)
    case ${2:?} in
      flatpak)
        scope=--system; flatpak info --user -- "${3:?}" >/dev/null 2>&1 && scope=--user
        flatpak_do $scope uninstall -y --noninteractive -- "$3" ;;
      *) sudo pacman -Rs --noconfirm -- "${3:?}" ;;
    esac ;;
  update)
    sudo pacman -Syu --noconfirm || exit
    if have paru; then paru -Sua --noconfirm --skipreview || exit; fi
    if have flatpak; then
      flatpak_do --user update -y --noninteractive; mine=$?
      flatpak_do --system update -y --noninteractive && exit $mine
    fi ;;
  *) sed -n '2,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
