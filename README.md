# Cabin

A desktop you walk around in. Apps are CD cases on a shelf, running apps sit on
the coffee table, and the TV is a real Wayland display.

![The room](docs/img/room.png)

It is a login session, not an app inside another desktop: choose **Cabin** at the
login screen and you wake up in the room. Light
follows the clock: sun through the patio doors by day, lamps and stars at night.

| ![The stove](docs/img/stove.png) | ![Night](docs/img/night.png) |
|---|---|
| ![The shelf](docs/img/shelf.png) | ![The Bazaar](docs/img/bazaar.png) |

Programs come from the Bazaar, where the shopkeeper waves to whoever walks up to the counter:

![The shopkeeper behind the counter](docs/img/shopkeeper.png)

The workbench shows how busy the computer is, on three curved screens next to a case with
its fans turning:

![The computer on the workbench](docs/img/computer.png)

The record player plays YouTube. Copy a link to a song or a playlist, paste it at the
player, and it becomes a record on your wall with its cover on the sleeve and the disc:

![Records on the wall, one of them playing](docs/img/records.png)

With more than one monitor the room goes on to the left and right, and any app can have
a side monitor to itself:

![Three monitors, with an editor on the left one](docs/img/monitors.png)

## Install

For **CachyOS, Arch Linux** and other systems with pacman. Paste this in a terminal:

```sh
curl -fsSL https://raw.githubusercontent.com/gleebly/cabin-desktop/main/install.sh | bash
```

It fetches what Cabin needs, builds it and adds it to the login screen. Then log out,
choose **Cabin** in the session list and log in. Your current desktop stays as it is.

| | |
|---|---|
| Look around first, in a window | `cabin-session --window` |
| Update | run the install line again |
| Needs | a 64-bit PC and a graphics card with OpenGL ES 3.1 (about 2014 or newer) |

To remove Cabin, log in to your other desktop and run:

```sh
curl -fsSL https://raw.githubusercontent.com/gleebly/cabin-desktop/main/install.sh | bash -s -- --remove
```

This takes away Cabin and the packages only it needed. Your apps and files stay. Two small
folders are left, which you can delete: `~/.cache/cabin-desktop` (build files) and
`~/.local/state/cabin` (logs).

Read [what the script does](install.sh) before you run it, as with any script from the
internet. Something wrong? See [troubleshooting](docs/SETUP.md#troubleshooting). Cabin is
young: keep another desktop installed next to it.

## Getting around

| Where | Keys |
|---|---|
| Walking | `WASD`, mouse or arrow keys to look, `Shift` to run, `E` or click to interact. In a window, `Esc` frees the mouse |
| Shelf | Scroll to page through a full category |
| Coffee table | Nine places for apps, and a pile on `0` for all others. `1` to `9` bring one to the TV from anywhere in the room, `0` goes through the pile. Look at a case: `E` shows it, `M` picks it up to swap it with another, `X` closes it |
| TV | `E` to use it, `F` to go straight to fullscreen, scroll for volume |
| Patio door | `E` opens and closes it |
| Front door | `E` to lock, sleep, log out, restart or shut down |
| Workbench | `E` for a terminal, system monitor, network or settings |
| Bazaar | `E` opens the shop: type to search, `Enter` installs or opens, `Del` removes, `Tab` for installed programs and updates, or use the mouse |
| Record player | `E` opens it: `Ctrl+V` pastes a YouTube link, typing searches, `Enter` plays. It also offers the link you copied last. Looking at the player, `X` pauses, `N` goes to the next song and scrolling sets its own volume |
| Records | `E` plays the one you look at, `X` takes it off the wall. Ten stand there; the player lists them all |
| Couch | `E` to sit down, walk to stand up |
| TV bench | Background apps show their tray icons here: `E` opens one, `X` shows its menu |
| Using the TV | `Ctrl+1` to `9` switch app, `Ctrl+0` goes through the pile, `Ctrl+Shift` and a number moves the app there, `Super+F` fullscreen, `Ctrl+Esc` stand up |
| Side monitors | `Super+Left` or `Super+Right` sends the app you use one monitor over, or the case you look at on the coffee table. It stays there while you walk. At the TV the mouse crosses all monitors; click an app to type in it |
| Anywhere | Tap `Super` and type to find an app, switch to one, play a record, or shut down (`/` also works while walking) |
| Anywhere | `Super+L` locks; volume and media keys work |

`--bare-f` makes plain `F` toggle fullscreen while using the TV. Apps then never
receive the letter f, which is why it is not the default. `Super` always belongs to Cabin.

- [Architecture](docs/ARCHITECTURE.md): data flow, state machine, Approach A against B
- [Roadmap](docs/ROADMAP.md): what is done, what is next, known gaps
- [Setup by hand](docs/SETUP.md): packages, environment, portals

Tests: `make test` for logic, and `make e2e` for everything else with real apps:
Wayland and X11 windows, game input, clipboard, search, tray, the Bazaar with a
stand-in pacman, the record player with a stand-in YouTube, and the whole login session in a virtual KWin. They run offscreen and never touch your own session.
