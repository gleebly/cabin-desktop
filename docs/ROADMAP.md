# Roadmap

| Part | State |
|---|---|
| Room, player, TV, shelf with real icons | Done, with grey-box art |
| Wayland apps on the TV | Done: Firefox, Alacritty, Konsole, KWrite |
| X11 apps and games | Done: Firefox on X11, OpenGL, Vulkan, SDL. Steam and Proton not tried yet |
| Walk / Focus / Fullscreen | Done |
| Login session: power, lock, volume, notifications, password prompts | Tested in a virtual KWin, not yet from a real login |
| Bazaar | Search tested, installing not yet |

## Next: living in it

1. First real login on this machine, then on bare metal.
2. Steam and a Proton game.
3. Programs that start with the session, such as Discord or Nextcloud.
4. A place for apps that hide in a system tray. Without one, start the app again from
   the shelf to bring its window back.
5. Screen blanking when idle, brightness keys, Bluetooth, media keys.
6. More than one monitor: today the others stay empty.
7. Screen sharing, drag and drop, middle-click paste, input methods, HiDPI scaling.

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
