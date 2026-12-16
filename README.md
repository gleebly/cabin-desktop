# Cabin

A desktop you walk around in. Apps are CD cases on a shelf, running apps sit on
the coffee table, and the TV is a real Wayland display.

![The room](docs/img/room.png)

This is a working prototype: the room is grey-box geometry, but the apps on the
TV are live, GPU-shared Wayland clients that take mouse and keyboard input.

    scripts/run.sh                  # nested in your current desktop
    scripts/run.sh --fullscreen --tv 3840x2160

| Where | Keys |
|---|---|
| Walking | `WASD`, mouse, `Shift` to run, `E` or click to interact, `Esc` frees the mouse |
| Shelf | Scroll to page through a full category |
| Coffee table | `E` puts that app on the TV, `X` closes it |
| TV | `E` to use it, `F` to go straight to fullscreen |
| Using the TV | `Ctrl+1`-`5` switch app, `Super+F` fullscreen, `Ctrl+Esc` stand up |

`--bare-f` makes plain `F` toggle fullscreen while using the TV. Apps then never
receive the letter f, which is why it is not the default.

- [Architecture](docs/ARCHITECTURE.md): data flow, state machine, Approach A against B
- [Roadmap](docs/ROADMAP.md): what is done, what is next, known gaps
- [CachyOS setup](docs/SETUP.md): packages, environment, portals

Tests: `make test` (logic) and `make e2e` (offscreen, with real Alacritty windows).
