<div align="center">

# Cabin

**A Linux Wayland desktop you walk around in.**

Apps are CD cases on a shelf, running windows sit on the coffee table, and the living-room TV is a real Wayland & X11 display.

[![Wayland](https://img.shields.io/badge/Wayland-Compositor-F5A623?style=flat-square&logo=wayland&logoColor=white)](docs/ARCHITECTURE.md)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?style=flat-square&logo=cplusplus&logoColor=white)](Makefile)
[![OpenGL ES 3.1](https://img.shields.io/badge/OpenGL%20ES-3.1-5586A4?style=flat-square&logo=opengl&logoColor=white)](docs/ARCHITECTURE.md#the-room)
[![Arch / CachyOS](https://img.shields.io/badge/Arch%20%7C%20CachyOS-pacman-1793D1?style=flat-square&logo=archlinux&logoColor=white)](#install)

[Tour](#tour-of-the-cabin) • [Install](#install) • [Controls](#controls--shortcuts) • [Configuration](#cli-options--environment) • [Architecture](#how-it-works) • [Building & Tests](#building--testing) • [Roadmap](#status--roadmap)

</div>

![The sunlit cabin with a live app on the TV, running apps on the coffee table, the Bazaar, and the workbench](docs/img/room.png)

**Cabin** is a full login session—not a toy app running inside another desktop. Choose **Cabin** at your login screen and you wake up inside a cozy timber cabin. Daylight tracks the real clock: warm sun streams through the patio doors by day, golden light washes across the deck at sunset, and interior lamps, string lights, a burning wood stove, and stars take over at night.

Everything in the room—every plank, cushion, pine tree, wildflower, PC fan, and the Bazaar shopkeeper—is generated procedurally in C++20 with custom GLES 3.1 shaders. There are zero external 3D models or texture files to download.

---

## Tour of the Cabin

### Atmosphere & Outdoors

Light follows your system clock across the entire day. Real-time shadow maps, a compute-shader bounced-light grid, screen-space varnish reflections, and a flickering wood stove give the room its warmth. Slide open the patio door (`E`) to step out onto the wooden deck, bench, stepping stones, and pine hills.

| Golden hour through the open patio door | Wood stove & night sky |
| :---: | :---: |
| ![Open sliding patio door at golden hour showing the deck, stepping stones, pines, and string lights](docs/img/patio.png) | ![Wood stove burning next to the bookshelf and starlit patio](docs/img/stove.png) |

<details>
<summary>View the cabin from the patio deck at night</summary>

<br>

![Exterior view of the timber cabin at night under the stars looking inside through the patio doors](docs/img/night.png)

</details>

---

### Apps: Shelf, Coffee Table & TV

Your installed `.desktop` applications are organized automatically across six color-coded wall bays (**Office**, **Internet**, **Games**, **Dev**, **System**, and **Media**) with real icons—and newly installed apps appear on the shelf automatically while you run.

Launching an app sends its CD case flying from the shelf onto the **coffee table**. Nine numbered places (`1`–`9`) hold your primary apps, and any additional running apps stack neatly on the **pile (`0`)** while continuing to run. Pick up cases by hand (`M`) to rearrange or swap slots, or switch instantly from anywhere with number keys.

| App shelves with live icons | Coffee table (9 places + `0` pile) |
| :---: | :---: |
| ![Bookshelf organized into glowing Media, System, Dev, Games, Internet, and Office categories](docs/img/shelf.png) | ![Coffee table holding nine numbered running app CD cases plus a stack on slot 0](docs/img/table.png) |

Walk up to the TV (or sit down on the couch with `E`) and press `E` to enter **Focus** mode or `F` to jump straight to **Fullscreen**.

- **Pixel-exact rendering:** App pixels bypass room lighting and post-processing completely, so code and UI text stay crisp.
- **Zero-copy Wayland + X11:** Native Wayland apps share GPU buffers directly via `linux-dmabuf-v1`. X11 apps and games start Xwayland on demand with Cabin acting as the X11 window manager, complete with pointer lock, relative mouse motion, resolution upscaling, and shared Wayland/X11 clipboard.
- **Zero overhead in fullscreen:** Pressing `Super+F` blits the app directly and stops rendering the 3D room, giving games and heavy workloads the GPU to themselves.

![TV Focus mode running Kate on Cabin's source code with the shortcut bar below](docs/img/tv-focus.png)

---

### The Bazaar (Software Store)

Need a new program? Walk over to the **Bazaar** counter in the corner. A low-poly shopkeeper (~3,000 flat facets) tracks you as you walk by, blinks, breathes, waves when you approach, and cycles through idle gestures.

Press `E` to open the Bazaar overlay and browse **Popular**, **Installed**, or **Updates**, or type to search across **pacman**, **paru** (AUR), and **Flatpak**.

| The shopkeeper behind the counter | The Bazaar package panel |
| :---: | :---: |
| ![Low-poly shopkeeper standing behind the wooden Bazaar counter](docs/img/shopkeeper.png) | ![Translucent Bazaar software store panel showing Firefox details and install/open controls](docs/img/bazaar.png) |

- **Safe privilege handling:** Cabin itself never runs as root. Package operations run in a hidden terminal; when `sudo` prompts for a password, the panel forwards it securely and immediately wipes it from memory.
- **Background jobs:** Closing the panel lets installs and updates finish in the background, and logging out waits safely until active package work completes.

---

### The Workbench (Live System Stats & PC)

On the right wall sits a triple-curved-monitor workbench with a wall-mounted load graph, backlit keyboard and mouse, headphones, and a glass-side PC case complete with spinning glowing fans, AIO water cooling, GPU, and braided cables.

The curved screens display real-time **CPU, RAM, and GPU usage**, **load history over time**, and **host specs** (hostname, kernel, uptime, and free disk space). Press `E` at the workbench to launch a **Terminal**, **System monitor** (`btop`/`top`), **Network** (`nmtui`), or **System Settings**.

| Three curved screens & peripherals | Inside the glass-side PC case |
| :---: | :---: |
| ![Workbench with three curved displays showing live CPU, RAM, and GPU metrics next to the PC tower](docs/img/workbench.png) | ![Close-up of the glowing glass-side PC case internals with spinning fans, GPU, and water cooler](docs/img/computer.png) |

---

### The Record Player (YouTube & Playlists)

On the front wall sits a wooden turntable below two record ledges. Copy any **YouTube video or playlist link** (or search directly inside the player), press `E` at the cabinet, and press `Enter`—the player offers your last copied YouTube link automatically.

Every link you play becomes a physical vinyl record standing on your wall with its album artwork on both the sleeve and the spinning disc. Up to ten sleeves stand on the wall ledges; the player panel lists your entire collection (saved in `~/.config/cabin/records`).

![Vinyl record sleeves on two wall ledges above a spinning turntable playing music](docs/img/records.png)

- **Gapless-feeling playlists:** Powered by `yt-dlp` and headless `mpv` (over a private IPC socket that exits cleanly with Cabin), Cabin resolves the next track while the current song plays so transitions start in under a second.
- **Independent controls:** Scroll while looking at the player to adjust music volume independently from system volume, press `X` to pause, `N` for next track, or use your keyboard's hardware media keys from anywhere in the room.

---

### Quick Search & Everyday Desktop Features

Tap `Super` from anywhere (or `/` while walking) to open Cabin's fuzzy **Quick Search**. From one box you can:

- **Switch** to any running app or activate a background **system tray** icon
- **Launch** any installed app from the shelf
- **Play** saved vinyl records, pause/skip music, or paste (`Ctrl+V`) a YouTube link straight into the record player
- **Jump** straight to a Bazaar package search or YouTube search
- **Lock, sleep, log out, restart, or shut down**

![Quick Search overlay showing running apps, installed apps, Bazaar install, and YouTube search](docs/img/search.png)

Cabin also wires up the everyday Linux desktop essentials:
- **System tray on the TV bench:** Background apps using `StatusNotifierItem` appear as icons along the TV stand (`E` to activate, `X` for their D-Bus menu).
- **Notifications & authentication:** Built-in `org.freedesktop.Notifications` toast service, plus `polkit` password prompts rendered directly on top of the TV with no slot needed.
- **Session integration:** Unlocks KWallet at login, honors `xdg-desktop-autostart.target` (skipping KDE-only entries), inhibits screen locking during video playback, and asks every app to close gracefully on logout/shutdown so unsaved work isn't lost.

---

### Multi-Monitor Support

With monitors directly to the left and/or right of your primary display, the 3D cabin extends seamlessly across all three screens using a single shared off-axis camera—so beams, walls, and furniture lines run straight across bezels at any viewing angle.

![Three monitors side by side with Kate editor on the left screen and the continuous 3D room across the center and right screens](docs/img/monitors.png)

- **Pin apps to side monitors:** Press `Super+Left` or `Super+Right` while using an app (or while looking at its CD case on the coffee table) to send it to an adjacent monitor. It stays visible there even while you walk around the room.
- **Seamless pointer & keyboard:** At the TV, your mouse crosses all monitors freely; hovering and scrolling work on any displayed app, and clicking gives it keyboard focus.
- **Hotplug-safe:** Unplugging a side monitor safely returns its app to the coffee table.

---

## Install

### System Requirements

| Requirement | Details |
| :--- | :--- |
| **OS** | 64-bit Linux (`x86_64` or `aarch64`); one-line installer targets **CachyOS, Arch Linux**, and other `pacman`-based distros |
| **GPU** | OpenGL ES 3.1 capable graphics card (roughly 2014 or newer, any current Mesa / EGL driver); falls back to simplified lighting / shared memory if unavailable |
| **Optional extras** | `btop` (workbench monitor), `networkmanager` (`nmtui`), `paru` (AUR in Bazaar), `flatpak` (Flatpak in Bazaar) |

### Quick Install (CachyOS & Arch Linux)

Paste this in a terminal:

```sh
curl -fsSL https://raw.githubusercontent.com/gleebly/cabin-desktop/main/install.sh | bash
```

This installs build tools if needed, builds the `cabin-desktop-git` package via `makepkg`, installs dependencies, and adds **Cabin** to your login screen without touching your existing desktop environment. Log out, choose **Cabin** in your display manager's session list, and log in.

> [!NOTE]
> Read [`install.sh`](install.sh) before running it, as with any script from the internet. Cabin is young—keep another desktop environment installed alongside it.

| Task | Command |
| :--- | :--- |
| **Preview in a window first** | `cabin-session --window` |
| **Update to the latest commit** | Run the install command above again |
| **Troubleshooting & manual setup** | See [docs/SETUP.md](docs/SETUP.md) |

### Uninstall

Log in to your other desktop and run:

```sh
curl -fsSL https://raw.githubusercontent.com/gleebly/cabin-desktop/main/install.sh | bash -s -- --remove
```

This removes Cabin and any packages installed solely for it. Your personal files and apps remain untouched. You may optionally delete the remaining user folders afterward:
- `~/.cache/cabin-desktop` — build cache
- `~/.local/state/cabin` — session logs
- `~/.config/cabin` and `~/.cache/cabin` — saved records and album cover cache (if used)

### Manual Build / Other Distributions

Install the required libraries (Wayland, `xkbcommon`, `libepoxy`, Mesa/EGL, SDL3, Pango/Cairo, `libpng`, `libjxl`, `librsvg`, `libxcb`, `xcb-util-wm`, `libsystemd`, Xwayland, KWin, `polkit-kde-agent`, `xdg-desktop-portal-gtk`, `mpv`, `yt-dlp`) and run:

```sh
git clone https://github.com/gleebly/cabin-desktop.git
cd cabin-desktop
make
sudo make install
```

See [docs/SETUP.md](docs/SETUP.md) for the exact package list, portal setup, autostart rules, and multi-monitor arrangement instructions.

---

## Controls & Shortcuts

### Movement & Camera

| Action | Keys |
| :--- | :--- |
| Walk / Strafe | `W` `A` `S` `D` |
| Run | Hold `Shift` |
| Look around | Mouse (or Arrow keys) |
| Interact | `E` or Left Click |
| Release mouse (windowed mode only) | `Esc` |

### Room Interactions

| Location | Controls |
| :--- | :--- |
| **App Shelf** | `E` or Click a CD case to launch; **Scroll** to page through a full category |
| **Coffee Table** | `1`–`9` bring a slot to the TV from anywhere; `0` cycles through the pile.<br>Looking at a case: `E` shows it on the TV, `M` picks it up to move/swap slots, `X` closes it |
| **TV** | `E` to use (Focus mode), `F` to jump straight to Fullscreen, **Scroll** for system volume |
| **Couch** | `E` to sit down facing the TV; walk (`WASD`) to stand back up |
| **Patio Door** | `E` to slide open or closed |
| **Front Door** | `E` for session menu: Lock, Sleep, Log out, Restart, or Shut down |
| **Workbench** | `E` for Terminal, System monitor, Network, or Settings |
| **Bazaar** | `E` to open: type to search, `Enter` installs/opens, `Del` removes, `Tab` switches between Popular / Installed / Updates (mouse supported) |
| **Record Player** | `E` to open: `Ctrl+V` pastes a YouTube link, type to search, `Enter` plays, `Space` pauses, `Left`/`Right` skips, `Tab` toggles Records/Songs.<br>Looking at the player: `X` pauses, `N` skips to next song, **Scroll** adjusts player volume |
| **Wall Records** | `E` plays/pauses the record you look at; `X` takes it off the wall |
| **TV Bench (Tray)** | `E` activates a background app's tray icon; `X` opens its context menu |

### Using Apps (TV Focus & Fullscreen)

| Action | Keys |
| :--- | :--- |
| Stand up / return to room | `Ctrl+Esc` |
| Toggle Focus ↔ Fullscreen | `Super+F` (or plain `F` when launched with `--bare-f`) |
| Switch active app | `Ctrl+1` through `Ctrl+9` |
| Cycle through the overflow pile | `Ctrl+0` |
| Move current app to another slot | `Ctrl+Shift+1` through `Ctrl+Shift+9` (or `0` for the pile) |

### Multi-Monitor & Global Shortcuts

| Action | Keys |
| :--- | :--- |
| Quick Search / Command Palette | Tap `Super` anywhere (or `/` while walking) |
| Send app to left / right monitor | `Super+Left` / `Super+Right` (while using an app, or looking at its case on the table) |
| Lock screen | `Super+L` |
| System volume & playback | Hardware Volume and Media keys work anywhere |

> [!TIP]
> `Super` always belongs to Cabin so you can never get trapped inside a window or game. Plain `F` is not bound inside Focus mode by default so apps can receive the letter `f`; pass `--bare-f` if you prefer bare `F` to toggle fullscreen.

---

## CLI Options & Environment

### Command-Line Flags

Run inside an existing desktop with `cabin-session --window [OPTIONS]` (installed) or `scripts/run.sh [OPTIONS]` (from a source checkout):

| Flag | Description |
| :--- | :--- |
| `--window [WxH]` | Run nested in a window (default `1600x900`) on a private D-Bus session |
| `--fullscreen` | Launch fullscreen (used automatically by the login session) |
| `--tv WxH` | Override the virtual TV resolution (default matches the primary monitor) |
| `--bare-f` | Allow plain `F` to toggle fullscreen while focused on the TV |
| `--sides` | Simulate side-monitor field of view |
| `--script FILE` | Execute an automated camera/input/screenshot script (used for testing) |

### Environment Variables

| Variable | Description |
| :--- | :--- |
| `CABIN_HOUR` | Pin the time of day for room lighting (e.g. `10.5`, `17.8`, `22`); defaults to the real clock |
| `CABIN_SIMPLE` | `1` enables simplified lighting for slower GPUs (disables GI, SSR, SSAO, AA); `0` forces full quality |
| `CABIN_TERMINAL` | Terminal emulator for Workbench & Bazaar (defaults to first found of `kitty`, `foot`, `alacritty`, `konsole`) |
| `CABIN_AUTH_AGENT` | Override the polkit authentication agent (defaults to `polkit-kde-agent`) |
| `CABIN_MUSIC_AO` | Override `mpv`'s audio output (`--ao`) for the record player (e.g. `null` for silence) |

---

## How It Works

Cabin uses an **in-process nested Wayland compositor** architecture. Rather than capturing windows over PipeWire from another compositor, Cabin *is* the compositor and renderer in a single C++20 process sharing one thread and one OpenGL ES 3.1 context—zero IPC hops on the frame path.

```text
login screen ──▶ cabin-session ──▶ kwin_wayland  (modesetting, hotplug, input devices, lock screen)
                                        │  no Plasma, no global shortcuts, no desktop effects
                                        ▼
                                  Cabin (C++20)  (3D room renderer + Wayland server + X11 WM)
                                   ├── Wayland clients (zero-copy DMA-BUF ──▶ EGLImage ──▶ TV texture)
                                   ├── X11 apps & games (on-demand Xwayland + built-in XWM)
                                   ├── Bazaar (pacman / paru / Flatpak) & Record Player (yt-dlp + mpv)
                                   └── Notifications, StatusNotifierItem tray, polkit, power & volume
```

### Rendering & Efficiency

- **Procedural world:** All geometry (`room.cpp`, `mesh.cpp`, `keeper.cpp`) and materials (`shaders.h`) are computed in code—wood grain, fabric, grass blades, fire, glass reflections, and sky.
- **Global illumination & reflections:** A `26 × 8 × 17` compute-shader bounced-light grid settles over ~70 frames after lighting changes and then costs nothing. A depth pre-pass cuts fragment shading work in half.
- **Adaptive frame pacing:** Cabin only renders the 3D room at full refresh rate while the camera or room objects are moving. Standing still drops room redraws to 30 Hz (20 Hz while focused on the TV, 0 Hz in Fullscreen), while active apps still update immediately on every commit.

Measured GPU share on an **AMD RX 7800 XT** driving **three 1080p monitors at 60 Hz**:

| State | GPU Share | Notes |
| :--- | :---: | :--- |
| Standing still | **14 %** | Room paces at 30 Hz for fire & garden animation |
| Walking / looking around | **25 %** | Full refresh rate across all 3 monitors (~2.8 ms/frame at peak clock) |
| Focused on the TV (active app) | **9 %** | App composites directly on top of the cached room |
| Fullscreen | **1 %** | Room rendering skipped completely |

> [!IMPORTANT]
> **Security model:** Cabin is a desktop environment, not a sandbox—apps run with your normal user privileges. However, apps cannot snoop each other's pixels or input through Cabin, clipboard access is restricted to the focused app, `.desktop` `Exec` lines never pass through a shell, and Cabin itself never runs as root.

---

## Building & Testing

### Project Layout

```text
cabin-desktop/
├── app/         3D room, procedural meshes, shopkeeper, shaders, UI panels, desktop services, main loop
├── core/        Wayland compositor core (compositor.cpp) and X11 window manager (xwm.cpp)
├── protocols/   Bundled Wayland XML protocol definitions
├── session/     Login session launcher (cabin-session), systemd target, desktop & portal configs
├── scripts/     Bazaar & music helpers, nested runner (run.sh), and offscreen E2E test suite
├── tests/       Pure C++ logic unit tests and synthetic Wayland/D-Bus/input test harnesses
├── pkg/         Arch Linux PKGBUILD
└── docs/        Architecture deep dive, manual setup guide, roadmap, and screenshots
```

### Running the Test Suite

All tests run completely offscreen and never touch your active desktop session:

```sh
# Fast unit tests for pure logic (mode state machine, coffee-table slots, .desktop parser, search, meshes)
make test

# Full offscreen end-to-end suite with real apps and virtual KWin:
# Wayland & X11 windows, game pointer lock, clipboard, search, system tray,
# Bazaar (mock pacman/sudo), Record Player (mock yt-dlp/mpv), and 3-monitor KWin
make e2e
```

---

## Status & Roadmap

Cabin runs as a real login session with Wayland/X11 apps, games, multi-monitor support, the Bazaar, and the Record Player. Key items currently on the roadmap:

- [ ] Bare-metal daily-driver hardening & Steam / Proton game verification
- [ ] Idle screen blanking, laptop brightness keys, and Bluetooth controls
- [ ] PipeWire screen sharing, input methods (IME), and HiDPI fractional scaling
- [ ] Legacy X11 system tray icons (pre-StatusNotifierItem)
- [ ] Interactive live terminals embedded directly on the workbench monitors

---

## Further Reading

- **[Architecture](docs/ARCHITECTURE.md)** — data flow diagrams, input state machine, rendering passes, multi-monitor projection, and design trade-offs
- **[Setup & Troubleshooting](docs/SETUP.md)** — manual dependencies, environment variables, portals, autostart, VM mouse tips, and recovery steps
- **[Roadmap](docs/ROADMAP.md)** — detailed status matrix of what is done, tested, and planned next
- **[Install Script](install.sh)** & **[PKGBUILD](pkg/PKGBUILD)** — full packaging details
