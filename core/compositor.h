// Embeddable nested Wayland compositor. Knows nothing about rooms, cameras or
// SDL: it turns Wayland clients into GL textures and takes input in window pixels.
// Single-threaded; every call needs the same current GLES 3 context (EGL-backed).
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <sys/types.h>

namespace cabin {

using WindowId = uint32_t;  // 0 = none

struct CompositorEvents {
  std::function<void(WindowId, pid_t)> mapped;
  std::function<void(WindowId)> unmapped;
};

struct WindowInfo {
  std::string title, appId;
  bool dmabuf = false;  // last frame arrived zero-copy
  uint64_t commits = 0;
};

class Compositor {
 public:
  Compositor();
  ~Compositor();
  Compositor(const Compositor&) = delete;
  Compositor& operator=(const Compositor&) = delete;

  // width/height: the virtual output, i.e. the TV's native resolution.
  bool init(int width, int height, int refreshMilliHz, CompositorEvents ev, std::string* err);
  const std::string& socketName() const;
  bool dmabufSupported() const;

  void dispatch();  // service clients; never blocks
  void flush();

  // Composites the window, its subsurfaces, dialogs and popups if anything
  // changed. Returns an RGBA8 texture whose first row is the window's top.
  unsigned texture(WindowId);
  void frameDone(WindowId, uint32_t ms);  // lets the client draw its next frame
  bool info(WindowId, WindowInfo*) const;
  void close(WindowId);

  // Keyboard focus; 0 releases all held keys and takes input away from clients.
  void focus(WindowId);
  void setLocks(bool caps, bool num);
  void pointerMotion(double x, double y, uint32_t ms);
  void pointerLeave();
  void pointerButton(uint32_t evdevButton, bool down, uint32_t ms);
  void pointerAxis(double dx, double dy, uint32_t ms);  // wheel clicks, +y = down
  void key(uint32_t evdevKey, bool down, uint32_t ms);

  struct Impl;  // defined in compositor.cpp

 private:
  std::unique_ptr<Impl> p;
};

}  // namespace cabin
