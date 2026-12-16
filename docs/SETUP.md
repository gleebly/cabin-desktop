# CachyOS setup

## Packages

    sudo pacman -S --needed base-devel wayland libxkbcommon libepoxy mesa \
        sdl3 pango cairo libpng alacritty
    sudo pacman -S --needed vulkan-radeon btop flatpak paru   # optional

Wayland protocol files are included in `protocols/`. GL must run on EGL (any
current Mesa). Without a GPU render node Cabin falls back to shared memory.

## Running

    scripts/run.sh [--fullscreen] [--tv WxH] [--window WxH] [--bare-f]

Use the script instead of `build/cabin`: it adds a private D-Bus session.
Otherwise single-instance apps see their copy already running on the host and open
their window there. Firefox also needs its own profile if it is already open
outside (`firefox -P`).

## Environment

Set for every app Cabin starts:

| Variable | Value | Why |
|---|---|---|
| `WAYLAND_DISPLAY` | `wayland-N` | Cabin's socket |
| `DISPLAY` | removed | keeps X11 apps from opening on the host |
| `XDG_SESSION_TYPE`, `XDG_CURRENT_DESKTOP` | `wayland`, `Cabin` | toolkits, `OnlyShowIn`, portals |
| `GDK_BACKEND`, `QT_QPA_PLATFORM`, `SDL_VIDEO_DRIVER` | `wayland` | GTK, Qt, SDL |
| `MOZ_ENABLE_WAYLAND` | `1` | older Firefox |
| `ELECTRON_OZONE_PLATFORM_HINT` | `wayland` | older Electron |

Read by Cabin:

| Variable | Use |
|---|---|
| `XKB_DEFAULT_LAYOUT`, `XKB_DEFAULT_VARIANT` | keyboard layout inside apps, e.g. `de`; default is `us` |
| `CABIN_TERMINAL` | terminal for the Bazaar and Workbench; default is the first of kitty, foot, alacritty, konsole |

## Portals

File pickers and "open link" go through xdg-desktop-portal, chosen by desktop name.
Create `~/.config/xdg-desktop-portal/cabin-portals.conf`:

    [preferred]
    default=gtk

and install `xdg-desktop-portal-gtk`. This setup has not been tested yet. Screen
sharing from inside Cabin does not work: it needs a capture protocol that the
compositor does not offer yet.

## Troubleshooting

- **An app never appears**: Cabin reports it after 3 s. Usual causes are an X11-only
  app or one already running outside.
- **`dmabuf off` at startup**: GL is running in software. Check `eglinfo -B`.
- **What an app is saying**: `WAYLAND_DEBUG=1 scripts/run.sh` logs its protocol traffic.
- **GPU shows n/a** on the workbench: the driver has no `gpu_busy_percent`, as in a VM.
