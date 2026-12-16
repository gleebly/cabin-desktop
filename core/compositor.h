// Embeddable nested Wayland compositor. Knows nothing about rooms, cameras or
// SDL: it turns Wayland clients into GL textures and takes input in window pixels.
// Single-threaded; every call needs the same current GLES 3 context (EGL-backed).
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <sys/types.h>
#include <vector>

namespace cabin {

using WindowId = uint32_t;  // 0 = none

struct CompositorEvents {
  std::function<void(WindowId, pid_t)> mapped;
  std::function<void(WindowId)> unmapped;
};

struct WindowInfo {
  std::string title, appId;
  bool dmabuf = false;  // last frame arrived zero-copy
  bool x11 = false;
  uint64_t commits = 0;
};

struct Cursor {
  enum Kind { Default, Hidden, Image } kind = Default;
  uint32_t serial = 0;  // changes whenever the rest does
  int w = 0, h = 0, hotX = 0, hotY = 0;
  std::vector<uint32_t> argb;  // premultiplied
};

class Compositor {
 public:
  Compositor();
  ~Compositor();
  Compositor(const Compositor&) = delete;
  Compositor& operator=(const Compositor&) = delete;

  // width/height: the virtual output, i.e. the TV's native resolution.
  // keymap: XKB text to give to clients; empty = build one from XKB_DEFAULT_*.
  bool init(int width, int height, int refreshMilliHz, const std::string& keymap, CompositorEvents ev, std::string* err);
  const std::string& socketName() const;
  // X11 apps: values for DISPLAY and XAUTHORITY. The display is "" if unavailable.
  // Xwayland is started as a child on first use; the caller reaps it.
  std::string x11Display() const;
  const std::string& x11Auth() const;
  bool dmabufSupported() const;
  dev_t gpu() const;  // the render node, 0 if unknown

  void dispatch();  // service clients; never blocks
  void flush();

  // Composites the window, its subsurfaces, dialogs and popups if anything
  // changed. Returns an RGBA8 texture whose first row is the window's top.
  unsigned texture(WindowId);
  bool fresh(WindowId) const;  // it changed since texture() was last called
  void frameDone(WindowId, uint32_t ms);  // lets the client draw its next frame
  bool info(WindowId, WindowInfo*) const;
  void close(WindowId);
  bool keepsAwake(WindowId) const;  // e.g. it is playing a video

  // Keyboard focus; 0 releases all held keys and takes input away from clients.
  void focus(WindowId);
  void setLocks(bool caps, bool num, uint32_t layout);
  void setKeymap(const std::string& text);  // the host's has changed
  // The pointer may be over another window than the one with the keyboard, when more
  // than one is on display. While a button is held it stays with the window it was pressed on.
  void pointerMotion(WindowId, double x, double y, uint32_t ms);
  void pointerLeave();
  bool dragging() const;  // something is being dragged, which may be dropped on another window
  // Raw mouse motion, sent alongside pointerMotion. While the pointer is locked
  // it is all the app gets, and the host should hide and pin its own cursor.
  void pointerRelative(double dx, double dy, uint32_t ms);
  bool pointerLocked() const;
  bool takeCursorHint(double* x, double* y);  // where the app wants the cursor after unlocking
  const Cursor& cursor() const;
  void pointerButton(uint32_t evdevButton, bool down, uint32_t ms);
  // In wheel clicks, +y = down. A touchpad moves by parts of one; clicks: whole ones completed by this.
  void pointerAxis(double dx, double dy, int clicksX, int clicksY, uint32_t ms);
  void key(uint32_t evdevKey, bool down, uint32_t ms);
  // For the desktop itself: the app that copied last writes its text into fd, which is
  // closed afterwards. False if nothing copied is text; fd is closed then too.
  bool paste(int fd);

  struct Impl;  // defined in compositor.cpp

 private:
  std::unique_ptr<Impl> p;
};

}  // namespace cabin
