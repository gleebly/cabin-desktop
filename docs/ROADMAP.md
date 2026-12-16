# Roadmap

| Part | State |
|---|---|
| Room, player, TV, shelf with real icons | Done, with grey-box art |
| Wayland apps on the TV | Done: Firefox, Alacritty, Konsole, KWrite |
| X11 apps and games | Done: Firefox on X11, OpenGL, Vulkan, SDL. Steam and Proton not tried yet |
| Walk / Focus / Fullscreen | Done |
| Login session: power, lock, volume, notifications, password prompts | Tested in a virtual KWin, first real login on 2026-12-16 started, but could not look around with a VM pointer (fixed since) |
| Search, tray icons and menus, media keys, shelf that updates itself | Done, tested with stand-in apps |
| Drag and drop, middle-click paste | Done between Wayland apps, not to or from X11 apps. Dragging tested inside Firefox only |
| Programs that start with the session | Wired up through systemd, not yet run in a real login |
| Video holds off the lock screen | Written, not tested |
| Bazaar | Install and remove tested with a stand-in pacman, not yet with a real package |

## Next: living in it

1. First real login on this machine, then on bare metal.
2. Steam and a Proton game.
3. Screen blanking when idle, brightness keys, Bluetooth.
4. More than one monitor: today the others stay empty.
5. Screen sharing, input methods, HiDPI scaling.
6. Tray icons for old X11 programs that predate StatusNotifierItem.

## Later: the real room

1. Spike: one live window texture in Godot through a DMA-BUF import. If it cannot
   hold 4K at the display's refresh rate, stay with the custom renderer.
2. Model the room from the floor plan. Animate cases from shelf to table.
3. Shopkeeper with package cards in place of the terminal, with libalpm for reading
   and a polkit helper for installs. The desktop itself never runs as root.
4. Live terminals on the workbench monitors.

## Differences from the floor plan image

The image shows INTERNET and OFFICE twice; the room has one shelf for each of the
six categories in the brief. The patio does nothing yet.
