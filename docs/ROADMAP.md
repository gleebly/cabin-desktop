# Roadmap

| Part | State |
|---|---|
| Room, player, TV, shelf with real icons | Done: modelled room, light by time of day, stove, garden, reflections |
| Wayland apps on the TV | Done: Firefox, Alacritty, Konsole, KWrite |
| X11 apps and games | Done: Firefox on X11, OpenGL, Vulkan, SDL. Steam and Proton not tried yet |
| Walk / Focus / Fullscreen | Done |
| Login session: power, lock, volume, notifications, password prompts | Tested in a virtual KWin, first real login on 2026-12-16 started, but could not look around with a VM pointer (fixed since) |
| Search, tray icons and menus, media keys, shelf that updates itself | Done, tested with stand-in apps |
| Drag and drop, middle-click paste | Done between Wayland apps, not to or from X11 apps. Dragging tested inside Firefox only |
| Programs that start with the session | Wired up through systemd, not yet run in a real login |
| Video holds off the lock screen | Written, not tested |
| Bazaar panel | Search, details and updates work with the real package lists. Install and remove tested with a stand-in pacman, not yet with a real package |
| Record player | Songs, playlists and search tried with the real YouTube and no loudspeaker. Liked songs tried with a real account in Floorp (Flatpak); other browsers are written, not tested. Other private playlists and videos that need a login do not work |
| Sitting on the couch | Done |
| Several monitors | Room and apps on the monitors left and right, tested with three virtual ones in KWin, not yet in a real login. Dragging from one to another is written, not tested |

## Next: living in it

1. Runs as a login session in a virtual machine; next is bare metal.
2. Steam and a Proton game.
3. Screen blanking when idle, brightness keys, Bluetooth.
4. Screen sharing, input methods, HiDPI scaling.
5. Tray icons for old X11 programs that predate StatusNotifierItem.

## Later: the room

1. Live terminals on the workbench monitors, which show load and system facts today.

## Differences from the floor plan image

The image shows INTERNET and OFFICE twice; the room has one shelf for each of the
six categories in the brief. The patio has a door that opens, and nothing to do yet.
