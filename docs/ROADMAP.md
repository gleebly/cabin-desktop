# Roadmap

| Phase | State | Evidence or what is missing |
|---|---|---|
| 1. Room, player, TV, shelf | Prototype done | Collision, sunken floor, patio and porch. Grey-box art |
| 2. `.desktop` -> CD cases | Prototype done | Six shelves, paging, localisation. No app icons on covers yet |
| 3. Real apps on the TV | Prototype done | Alacritty and Firefox over DMA-BUF; Konsole and KWrite over shared memory |
| 4. Walk / Focus / Fullscreen | Prototype done | Unit tests and `make e2e` |
| 5. Bazaar | First version | Terminal UI. The search is tested; installing is not |
| 6. Daily use | Next | Below |
| 7. The real room | Later | Godot, art, animation |
| 8. Own session | Later | Bare metal, login and lock screen |

## Phase 6: daily use

In this order:

1. **Xwayland.** X11-only apps, including Steam and most Proton games, cannot
   open at all today. This is the biggest gap and the main reason to move the core
   to Smithay or wlroots.
2. **Pointer lock and relative motion**, for games and 3D apps.
3. **App icons** on the covers, from the icon theme.
4. **Keyboard layout** from the host. For now, set `XKB_DEFAULT_LAYOUT`.
5. **App cursors**, HiDPI scaling, drag and drop, middle-click paste, input methods.
6. **Measure** frame time and latency at 4K on bare metal. Nothing has been
   measured so far. Targets: under 4 ms GPU time, and no more than one frame of
   added latency.

Done when: a full working day in Cabin without going back to Plasma.

## Phase 7: the real room

1. Spike: one live window texture in Godot through a DMA-BUF import. If that
   cannot hold 4K at the display's refresh rate, stay with the custom renderer.
2. Model the room from the floor plan. Animate cases from shelf to table.
3. Shopkeeper with package cards in place of the terminal. Use libalpm for reading
   and PackageKit or a polkit helper for installs; never run the shell as root.
4. Live terminals on the workbench monitors. The core can already texture several
   windows at once.

## Phase 8: own session

1. Try SDL's KMSDRM backend from a TTY (`SDL_VIDEO_DRIVER=kmsdrm`). It may give a
   bare-metal Cabin with little new code. Untested.
2. Session file for the login manager, multi-monitor, hotplug, suspend.
3. Direct scanout of the app's buffer in Fullscreen.
4. The porch as lock screen: a separate PAM-backed locker. It must fail closed, so
   the room's own door must never be the thing guarding the session.

## Differences from the floor plan image

The image shows INTERNET and OFFICE twice; the room has one shelf for each of the
six categories in the brief. The patio and porch can be walked on but do nothing.
