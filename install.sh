#!/usr/bin/env bash
# Installs or updates Cabin on CachyOS, Arch and other systems that use pacman:
#   curl -fsSL https://raw.githubusercontent.com/gleebly/cabin-desktop/main/install.sh | bash
# Take it away again:
#   curl -fsSL https://raw.githubusercontent.com/gleebly/cabin-desktop/main/install.sh | bash -s -- --remove
set -euo pipefail

say() { printf '\n\033[1;33m%s\033[0m\n' "$*"; }
die() { printf '\n\033[1;31m%s\033[0m\n' "$*" >&2; exit 1; }

# Files of a "sudo make install" from before there was a package
old_files() {
  local f
  for f in /usr/local/bin/cabin-session /usr/local/lib/cabin /usr/local/lib/systemd/user/cabin-session.target \
           /usr/share/wayland-sessions/cabin.desktop /usr/share/xdg-desktop-portal/cabin-portals.conf; do
    if [ -e "$f" ] && ! pacman -Qqo "$f" >/dev/null 2>&1; then echo "$f"; fi
  done
}
remove_old() {
  local old
  mapfile -t old < <(old_files)
  [ ${#old[@]} -eq 0 ] || sudo rm -rf -- "${old[@]}"
}

main() {
  [ "$(id -u)" -ne 0 ] || die "Run this as yourself, not as root. It asks for your password when it needs it."
  command -v pacman >/dev/null || die "Cabin's installer needs CachyOS, Arch or another system with pacman. Building by hand: https://github.com/gleebly/cabin-desktop/blob/main/docs/SETUP.md"
  # Questions come from the keyboard, also when this script itself comes through a pipe.
  local ask=()
  if (exec </dev/tty) 2>/dev/null; then exec 3</dev/tty; else exec 3</dev/null; ask=(--noconfirm); fi

  if [ "${1:-}" = --remove ]; then
    if pacman -Qq cabin-desktop-git >/dev/null 2>&1; then sudo pacman -Rs "${ask[@]}" cabin-desktop-git <&3; fi
    remove_old
    say "Cabin is gone. Choose your other desktop at the next login."
    return
  fi

  say "1/3  Tools for building"
  local need
  mapfile -t need < <(pacman -T base-devel git || true)
  if [ ${#need[@]} -gt 0 ]; then
    sudo pacman -S --needed "${ask[@]}" "${need[@]}" <&3 || die "That did not work. Bring the system up to date with: sudo pacman -Syu   Then run this again."
  else
    echo "Already there"
  fi

  say "2/3  Building Cabin (a minute or two)"
  local dir=${XDG_CACHE_HOME:-$HOME/.cache}/cabin-desktop
  mkdir -p "$dir"
  cd "$dir"
  curl -fsSL -o PKGBUILD https://raw.githubusercontent.com/gleebly/cabin-desktop/main/pkg/PKGBUILD || die "Could not download Cabin. Is the internet there?"
  makepkg -sCf "${ask[@]}" <&3 || die "Building failed. If packages could not be found, run: sudo pacman -Syu   Then run this again."

  say "3/3  Installing"
  local pkg
  pkg=$(makepkg --packagelist | head -n 1)
  sudo pacman -U "${ask[@]}" --overwrite '/usr/share/wayland-sessions/cabin.desktop,/usr/share/xdg-desktop-portal/cabin-portals.conf' "$pkg" <&3
  remove_old

  say "Done. Log out, choose \"Cabin\" in the session list of the login screen, and log in."
  echo "Your current desktop stays as it is. To look around first, in a window: cabin-session --window"
}
main "$@"
