# Setup

The [install line](../README.md#install) does all of this for you. The rest of this page is
for building by hand, for developing, and for when something goes wrong.

## Packages

    sudo pacman -S --needed base-devel wayland libxkbcommon libepoxy mesa \
        sdl3 pango cairo libpng libjxl librsvg xorg-xwayland libxcb xcb-util-wm \
        kwin polkit-kde-agent xdg-desktop-portal-gtk alacritty \
        pacman-contrib archlinux-appstream-data mpv yt-dlp ffmpeg curl
    sudo pacman -S --needed vulkan-radeon btop flatpak paru   # optional

Wayland protocol files are included in `protocols/`. GL must run on EGL and
offer OpenGL ES 3.1 (any current Mesa). Without a GPU render node Cabin falls back to shared memory.

## Installing the session

    make
    sudo make install

Use this or the install line, not both: the install line removes what this installed.

This adds a "Cabin" entry to the login screen. Plasma stays as it is and remains
selectable. Log out, choose Cabin in the session list, and log in.

With automatic login you skip that list: log out once to reach it. Change the
automatic session only after Cabin has proved itself, in `/etc/plasmalogin.conf`:
`Session=cabin.desktop`.

**If something goes wrong:** `Ctrl+Alt+F3` opens a text console. Log in there and run
`loginctl terminate-session` with the Cabin session's number from `loginctl`, then
choose Plasma. The log is `~/.local/state/cabin/session.log`.

## Running in a window

    scripts/run.sh [--fullscreen] [--tv WxH] [--window WxH] [--bare-f]

The script adds a private D-Bus session, so apps already running outside do not
grab the new window. Firefox also needs its own profile then (`firefox -P`). The
door only offers to leave: power controls belong to the desktop outside.

## Environment

Set for every app Cabin starts:

| Variable | Value | Why |
|---|---|---|
| `WAYLAND_DISPLAY`, `DISPLAY`, `XAUTHORITY` | Cabin's own | where windows go |
| `XDG_SESSION_TYPE`, `XDG_CURRENT_DESKTOP` | `wayland`, `Cabin` | toolkits, `OnlyShowIn`, portals |
| `QT_QPA_PLATFORM` | `wayland;xcb` | Wayland first, X11 if needed |
| `MOZ_ENABLE_WAYLAND`, `ELECTRON_OZONE_PLATFORM_HINT` | `1`, `auto` | older Firefox and Electron |

SDL and GTK are left to choose, because forcing Wayland breaks older X11 games.

Read by Cabin:

| Variable | Use |
|---|---|
| `CABIN_AUTH_AGENT` | password prompt program; default is KDE's |
| `CABIN_SIMPLE` | `1` for simpler light on a slow GPU, `0` to force the full look |
| `CABIN_HOUR` | fixed time of day for the light, such as `10` or `21.5`; default is the clock |
| `CABIN_MUSIC_AO` | sound output of the record player, as in mpv's `--ao`; `null` for silence |
| `CABIN_TERMINAL` | terminal for the Bazaar and Workbench; default is the first of kitty, foot, alacritty, konsole |

The keyboard layout is taken from KWin, or from the desktop outside.

## Monitors

The room opens on your primary monitor and continues on the ones directly left and right of
it. Choose the primary one, and how they are arranged, in Plasma under System Settings >
Display & Monitor, then log in to Cabin again. If none is primary, Cabin takes the middle
one. A fourth monitor, or one above or below, stays black. Apps on a side monitor are drawn
at the resolution of the primary one and scaled.

Unplugging a side monitor brings its app back to the coffee table.

## Programs that start with the session

Entries in `~/.config/autostart` and `/etc/xdg/autostart` start with Cabin, through
systemd's `xdg-desktop-autostart.target`. Entries meant only for KDE are skipped. To
keep one out of Cabin, add `NotShowIn=Cabin;` to a copy in `~/.config/autostart`.

## Portals

The install adds `cabin-portals.conf`, which selects the GTK file picker. Not yet
tested in a real login. Screen sharing does not work yet.

## Troubleshooting

- **Looking around in a virtual machine**: the default "tablet" pointer reports positions
  rather than movement. Cabin then turns the view with the position: from one side of the
  screen to the other is a bit more than all the way round. For normal, endless mouse
  look, remove the "Tablet" device from the machine's settings (the viewer then captures
  the mouse when you click) or pass a USB mouse through. Arrow keys always work.
- **An app never appears**: Cabin says so 3 s after it exits. In a window,
  the usual cause is a copy already running outside.
- **`dmabuf off` at startup**: GL is running in software. Check `eglinfo -B`.
- **What an app is saying**: `WAYLAND_DEBUG=1 scripts/run.sh` logs its protocol traffic.
- **GPU shows n/a** on the workbench: the driver has no `gpu_busy_percent`, as in a VM.
