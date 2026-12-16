#!/usr/bin/env bash
# The Bazaar: search and install packages from pacman, paru (AUR) and Flatpak.
# Runs in a terminal on the TV. Installs go through each tool's own confirmation
# prompt, and pacman asks for your password itself; nothing here runs as root.
set -u
bold=$'\e[1m' green=$'\e[32m' dim=$'\e[2m' off=$'\e[0m'
have() { command -v "$1" >/dev/null; }

search() { # prints "source<TAB>package<TAB>description"
  local q=$1
  pacman -Ss -- "$q" 2>/dev/null | awk '/^[^ ]/ {split($1,a,"/"); n=a[2]; i=/\[installed/?" (installed)":""; next} {sub(/^ +/,""); print "pacman\t" n "\t" $0 i}'
  have paru && paru -Ssa -- "$q" 2>/dev/null | awk '/^[^ ]/ {split($1,a,"/"); n=a[2]; next} {sub(/^ +/,""); print "aur\t" n "\t" $0}'
  have flatpak && flatpak search --columns=application,description -- "$q" 2>/dev/null | awk -F'\t' '$1 ~ /\./ {print "flatpak\t" $1 "\t" $2}'
}

# Exact matches first, then names starting with the query, then the rest. CachyOS
# carries many packages in several repos; pacman picks the repo, so list them once.
rank() { awk -F'\t' -v q="$1" '!seen[$1 FS $2]++ {r = $2==q ? 0 : index($2,q)==1 ? 1 : index($2,q) ? 2 : 3; print r "\t" $0}' | sort -s -n -k1,1 | cut -f2-; }

if [[ ${1:-} == --search ]]; then search "${2:?query}" | rank "$2"; exit; fi

pause() { read -rsn1 -p $'\nPress any key to continue '; echo; }

install_one() { # source, package
  case $1 in
    pacman) sudo pacman -S --needed -- "$2" ;;
    aur) paru -S --needed -- "$2" ;;
    flatpak) flatpak install -- "$2" ;;
  esac
}

shop() { # query
  local q=$1 rows n i src name desc
  mapfile -t rows < <(search "$q" | rank "$q" | head -n 25)
  if ((${#rows[@]} == 0)); then echo "\"Nothing like that in stock.\""; return; fi
  for i in "${!rows[@]}"; do
    IFS=$'\t' read -r src name desc <<<"${rows[i]}"
    printf '%s%3d%s  %-8s %s%-28s%s %s\n' "$green" $((i + 1)) "$off" "$src" "$bold" "$name" "$off" "${desc:0:90}"
  done
  read -erp "Number to install (empty to search again): " n
  [[ $n =~ ^[0-9]{1,3}$ ]] && n=$((10#$n)) && ((n >= 1 && n <= ${#rows[@]})) || return
  IFS=$'\t' read -r src name _ <<<"${rows[n - 1]}"
  if install_one "$src" "$name"; then echo "\"Pleasure doing business. It's on your shelf.\""
  else echo "\"That didn't go through.\""; fi
}

remove() {
  local q name
  read -erp "Remove which package? " q
  [[ -n $q ]] || return
  if pacman -Qq -- "$q" >/dev/null 2>&1; then sudo pacman -Rs -- "$q"; return; fi
  if have flatpak && flatpak info -- "$q" >/dev/null 2>&1; then flatpak uninstall -- "$q"; return; fi
  echo "\"You don't own that. Did you mean one of these?\""
  pacman -Qq | grep -iF -- "$q" | head -n 10
}

update() {
  if have paru; then paru -Syu; else sudo pacman -Syu; fi
  have flatpak && flatpak update
}

printf '%s\n' "${green}${bold}THE BAZAAR${off}" "\"Welcome in. What are you looking for?\"" ""
have paru || echo "${dim}(paru is not installed, so no AUR results)${off}"
have flatpak || echo "${dim}(flatpak is not installed, so no Flatpak results)${off}"

[[ -n ${1:-} ]] && shop "$1"
while read -erp $'\nSearch, or :update  :remove  (empty to leave): ' q && [[ -n $q ]]; do
  case $q in
    :u*) update; pause ;;
    :r*) remove; pause ;;
    *) shop "$q" ;;
  esac
done
