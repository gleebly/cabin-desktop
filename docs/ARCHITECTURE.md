# Architecture

## The session

```
login screen -> cabin-session -> kwin_wayland        screens, input devices, hotplug, lock screen
                                    |  no Plasma, no global shortcuts, no effects
                                    v
                                  Cabin (fullscreen)  the desktop itself
                                    |-- its own Wayland server ---> Wayland apps
                                    |-- Xwayland + window manager -> X11 apps and games
                                    |-- notifications, password prompts, power, volume
                                    +-- sets up the user's D-Bus and systemd environment
```

KWin is used purely as a display driver. Writing that layer ourselves (Approach B)
would mean redoing modesetting, hotplug, seats and a lock screen that must never
fail, for no visible gain. It costs one extra composition step.

- If Cabin crashes it is restarted, up to three times. Apps open at the time are lost.
- KWin runs with a copy of your screen, keyboard and mouse settings. Change them in
  System Settings from a Plasma session; they apply at the next login.
- Password prompts (polkit) are shown on the TV above everything, with no slot needed.
- Leaving asks every app to close first. If one stays open, for example to ask about
  unsaved work, leaving is cancelled and the door then offers to leave anyway.

## Decision

**Approach A, with the compositor inside the 3D process.** Cabin is one program:
a small Wayland server, a room renderer and a state machine sharing one thread
and one GL context. There is no separate headless compositor, no PipeWire
capture and no IPC on the frame path.

| | A: nested, in-process (built) | A: nested, separate process | B: bare metal (DRM/KMS) |
|---|---|---|---|
| Frame path | client DMA-BUF -> GL texture | client -> compositor -> PipeWire or socket -> engine | client DMA-BUF -> GL/Vulkan texture |
| Added copies | 1 on the GPU (window flattening) | 1-2, plus a process hop | 1, or 0 with direct scanout |
| Input | function call | needs a protocol | libinput, owned by us |
| Crash of the room | closes the apps | apps can survive | closes the session |
| Development | runs in a window | runs in a window | needs a spare TTY or VM |
| Also needed | - | IPC protocol, sync | modesetting, seats, hotplug, VT switching, locking |

B is not a rewrite of A. The compositor core (`core/`) has no idea a room exists,
so going bare metal replaces only the window and input layer under it.

**Why not PipeWire?** It is for capturing windows that belong to *another*
compositor. Here we are the compositor and already hold the buffers. PipeWire
becomes relevant for the reverse: letting apps screen-share the TV.

**Language and engine.** The prototype is C++20 on libwayland-server, SDL3 and
GLES 3. The trade-offs for the next stage:

- *Godot 4* would add an editor and animation tools. Since the room got its own
  renderer (below) it is no longer needed for the look. The core can be wrapped as a GDExtension. The work is texture sharing: Godot
  renders with Vulkan, so the flattened window texture must be exported as a
  DMA-BUF and imported through `RenderingDevice`, with explicit sync. Prove that
  in isolation before moving art across.
- *Smithay* or *wlroots* could replace the hand-written protocol code if it becomes
  a burden. The interface in `core/compositor.h` is small so that stays possible.

## The room

`room.cpp` builds the furniture in code, `mesh.cpp` has the shapes it uses, and
`scene.cpp` with `shaders.h` light it. Nothing is loaded from disk, and wood,
cloth and grass are computed in the shader, so there are no textures to install.

`keeper.cpp` builds the shopkeeper: some 3000 flat facets, each a slightly different
shade. The fraction of a corner's material number tells the vertex shader how much
that corner follows the head (.1 not at all, .9 fully, .97 an eye that blinks), and
its `v` which part of an arm it belongs to (1 upper, 2 lower, negative on the right).
`KeeperIdle` decides each frame what to do (wave, stroke the beard, set the cap right,
...) and hands the angles of the joints to the shader as a `KeeperPose`, so moving
costs no new geometry. The fans of the computer turn the same way, marked with .03.

The three screens of the workbench lie on one circle (`screenAt` in `room.cpp`), and
`Scene::picture` can bend a picture to fit them.

- **Sun, moon and lamps** cast shadows from shadow maps, drawn again only when
  something moves or a minute has passed.
- **Bounced light** comes from a 26 x 8 x 17 grid of points. A compute shader
  follows rays from each point to the boxes of the room. It settles over some 70
  frames after a change and then costs nothing.
- **Reflections** on floors and tables come from the frame before: a half size pass
  follows rays across that picture and softens the result like varnish does. What is
  off screen falls back to the bounced light, the TV and the doorway.
- **Corners, sunbeams and glow** are separate passes at reduced size.
- **Glass** in the patio door is drawn last, over what is behind it, with a faint mirror
  image of the room or the sky.
- **The app picture skips all of that**: its pixels are marked, and the last pass
  shows them unchanged, so text on the TV stays exact. Fullscreen draws no room.

- **Depth comes first**, in a pass of its own, so light is worked out only for what is
  in front. That halves the time for the room.

Software rendering uses a simple mode without bounced light, reflections, corner
shadows and edge smoothing.

## The Bazaar

`bazaar.cpp` draws the panel and `scripts/bazaar.sh` answers its questions with
pacman, paru and Flatpak, in the background. Installing, removing and updating run
on a terminal of their own that nobody sees: `sudo` asks for the password there, the
panel recognises the question and passes on what you type, then wipes it. Cabin
itself never runs as root. The work survives closing the panel, and logging out
waits until it is done.

## The record player

`music.cpp` draws the panel (what it shares with the Bazaar is in `panel.cpp`) and keeps the
records, a link and its songs each, in `~/.config/cabin/records`. `scripts/music.sh` asks
yt-dlp what is behind a link or a search and fetches covers into `~/.cache/cabin/covers`.

mpv makes the sound: one process without a window, steered with JSON messages over a socket
it inherits. When Cabin goes, the socket closes and mpv quits. Cabin decides what comes next
and hands mpv one song at a time. Finding a song on YouTube takes about four seconds, and
YouTube refuses the address for a few more, so the next song is looked up while one plays;
then it starts within a second. If such an address has gone stale, mpv gets the plain link.
YouTube refuses a good song now and then, so each gets a second attempt before Cabin skips it.

The songs you like are list `LM` on YouTube, which only its owner can see. For that list (and
`LL`, liked videos) `music.sh` has yt-dlp read the cookies of a browser: it tries those that
have any, the one used last first, until one is signed in. Nothing else uses the login, so the
songs themselves are played without an account, and Cabin stores no part of it. This record
always starts shuffled, whatever the Shuffle setting of the others. Playing a list asks for it
again, and what is new joins the songs still to come.

Copied text reaches Cabin through `Compositor::paste`, which asks the app that owns the
clipboard, as any other app would. Cabin reads it when you press `Ctrl+V` in a panel, and
when the record player is opened, to offer a YouTube link. Anything else is dropped.

## Data flow

```
 App Shelf                                        Bazaar / Workbench
 .desktop files                                   bazaar.sh, btop
     | scanDesktopApps, execToArgv                     | in a terminal
     +---------------------+---------------------------+
                           v
                    SlotTable.place() --- 1 to 9 taken? ---> top of the pile
                           v
                    posix_spawn
                    WAYLAND_DISPLAY=wayland-N
                           |
 ==========================|================================ process boundary ==
                           v
   +------------ client (Firefox, Alacritty, Konsole...) -----------+
   |  GPU: DMA-BUF fds + modifiers        CPU: wl_shm pool          |
   +--------|----------------------------------|--------------------+
            | linux-dmabuf-v1                  | wl_shm              ^
 ===========|==================================|=====================|==========
            v                                  v                     |
   EGLImage (zero-copy)               glTexSubImage2D (damage)       |
            +----------------+-----------------+                     |
                             v                                       |
   flatten: window + subsurfaces + dialogs + popups                  |
   into one TV-sized RGBA8 texture with mipmaps                      |
            |                                                        |
            +--> Walk, Focus: textured quad on the TV mesh           |
            |                 (its average colour lights the room)   |
            +--> Fullscreen:  letterboxed blit, room not drawn       |
                             |                                       |
                             v                                       |
                 SDL_GL_SwapWindow -> host compositor                |
                             |                                       |
                 wl_surface.frame done ------------------------------+
                                                                     |
   host input -> SDL -> ModeMachine --- World ---> walk, interact    |
                             |--------- Consumed, Slot -> shell      |
                             +--------- App --> HID->evdev key ------+
                                                pixel->TV plane->px
```

PipeWire sits beside this, unused on the display path. Apps' audio goes straight
to the host's PipeWire server.

## Input state machine (`app/modes.h`)

```
               E at TV                     Super+F
   +------+ -----------> +-------+ ------------------> +------------+
   | WALK |              | FOCUS |                     | FULLSCREEN |
   +------+ <----------- +-------+ <------------------ +------------+
      ^  |    Ctrl+Esc                     Super+F          |   ^
      |  +--------------------- F at TV ---------------------|---+
      +------------------------ Ctrl+Esc --------------------+
```

| | Walk | Focus | Fullscreen |
|---|---|---|---|
| Host pointer | locked, turns the camera | free | free |
| Keyboard | room | app, after shell shortcuts | app, after shell shortcuts |
| Host shortcuts | active | inhibited | inhibited |
| Camera blend | 0 | 1 | 2 |

- **Entering** takes 0.45 s. Input is swallowed until the camera arrives, so the
  `E` that opened the TV, or a stray click, never lands in the app.
- **Leaving** is immediate: the app loses keyboard focus in the same event as
  `Ctrl+Esc`, and the camera glides back afterwards. The Wayland `leave` event
  releases every held key, so nothing sticks.
- A key release is forwarded only if the app saw the press.
- If the app on the TV closes, the nearest slot takes over. With none left, the
  player stands up.

**Two conflicts in the original brief.** Plain `F` cannot toggle fullscreen while
an app has the keyboard, or nobody could type the letter f; hence `Super+F`, with
`--bare-f` for the literal behaviour. `Ctrl+1` to `0` is implemented as specified, but
it does shadow browser tab switching. `Super+1`-`5` would avoid that.

### Cursor mapping

In Focus and Fullscreen the camera faces the TV squarely at distance `d`:

    t = tan(fov/2) * d
    u = 0.5 + (2*mx/W - 1) * aspect * t / tvWidth
    v = 0.5 + (2*my/H - 1) * t / tvHeight

`(u, v)` times the TV resolution gives window pixels. The compositor then finds
the topmost surface there, honouring input regions, and sends surface-local
coordinates. While a button is held, the pressed surface keeps the pointer.
Outside the screen the pointer leaves the app.

## X11 and games (`core/xwm.cpp`)

- Xwayland starts with the first X11 app and is guarded by an access cookie. If it
  crashes, only X11 apps are lost and the next one gets a fresh server.
- Cabin is the X11 window manager: normal windows fill the TV, dialogs and
  fixed-size windows are centred, menus appear where the app puts them.
- A game that switches resolution is upscaled to the TV, and clicks stay aligned.
- Mouse look works through pointer lock and raw motion. Both end the moment you press
  `Ctrl+Esc`, whatever the game does.
- Copy and paste works between X11 and Wayland apps, for the focused app only.

## More than one monitor

Cabin has a window on the primary monitor and one on each monitor beside it. All three
share one GL context and one scene.

- **The room** is one picture from one camera, as large as all monitors that show the room
  together (off-axis projection, `Scene::View`), and each monitor shows its part of it
  (`Scene::show`). So lines run straight across the edges at any angle. Where a monitor sits
  comes from the arrangement in the system's settings. With monitors to the side the view
  is lower (0.7 instead of 1.1 radians high): a flat picture that wide would otherwise be
  stretched a lot at its ends.
- **Apps** belong to a slot as always; `SlotTable` also knows which slot is on which
  screen and which screen has the keyboard. A side with no app shows the room.
- **Pointer and keyboard are separate**: hovering and scrolling work in any app on
  display, typing goes to the one clicked last. Pointer lock needs both.
- **Pace**: the middle monitor sets it, see below.
- KWin gives each window its monitor. Which one is primary is asked over a short
  connection of its own (`monitors.cpp`), because SDL does not know.

## When things are drawn

The room takes most of the GPU's time, so `Cabin::draw` asks each frame what is new:

| | Room | App on the TV |
|---|---|---|
| Walking, looking around, anything moving | every frame | with the room |
| Standing still | 30 times a second, for the fire and the garden; 60 while an app in view draws | with the room |
| At the TV | 20 times a second | on top of the room as last drawn, whenever it has a new picture |
| Fullscreen | not at all | whenever it has a new picture |

An app on a side monitor is also drawn only when it changed. A frame with nothing new is
skipped, and the clock keeps the pace instead of the monitor. If something new moves in
the room, make it call `live()`, or it will move at 30 pictures a second; for prompts and
panels that is `stir()`. The script command `pictures MIN MAX` tests this.

## Performance

Share of an RX 7800 XT that Cabin uses with three 1080p monitors at 60 Hz, at the modest
clock speed the card picks for this, before and after the rules above:

| | Before | After |
|---|---|---|
| Standing still | 39 % | 14 % |
| Looking around | 36 % | 25 % |
| At the TV, with an app that draws all the time | 23 % | 9 % |
| Fullscreen | 1 % | 1 % |

Before, the share also doubled at 120 Hz. Now only moving depends on the refresh rate.
One picture for all three monitors takes 2.8 ms at full clock speed (4.5 before). Input latency has
not been measured.

## Coffee table (`app/slots.h`)

- A window belongs to the slot whose process is its ancestor. Otherwise (second
  windows, apps that detach) it takes a free slot of its own.
- Dialogs with a parent are drawn over it and use no slot.
- Places 1 to 9 fill first; what comes after lies on the pile, the latest on top, and
  runs like the others. When a place frees up, the top of the pile moves there.
- `put()` is every rearrangement: to a place (swapping with what is there) or onto the
  pile. Screens keep showing the same app. `arrange()` sees that a case lies elsewhere
  than before and lets it glide there.
- When an app replaces its window, as games do at start-up, it keeps its slot.
- An app that exits without ever showing a window gives its slot back after 3 s.
- Hidden apps get one frame callback per second: they keep running without
  rendering at full speed.

## Security

Nested apps have the same access as any app you run: this is not a sandbox. Apps
cannot read each other's input or pixels through Cabin, and the clipboard goes
only to the focused app. `Exec` lines never pass through a shell.
