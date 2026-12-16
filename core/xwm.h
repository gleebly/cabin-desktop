// X11 support: runs a rootless Xwayland and acts as its window manager.
// Reports plain window data; the compositor decides what to do with it.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <sys/types.h>
#include <vector>

struct wl_client;
struct wl_display;

namespace cabin {

struct XWin {
  uint32_t win = 0;
  int x = 0, y = 0, w = 1, h = 1;
  bool overrideRedirect = false;  // menus and tooltips: positioned by the app, never managed
  bool mapped = false, fullscreen = false, dialog = false;
  bool takesInput = true, takeFocus = false, canDelete = false;
  uint32_t transientFor = 0;
  pid_t pid = 0;
  std::string title, cls;
  int maxW = 0, maxH = 0;
  int emuW = 0, emuH = 0;  // resolution the game switched to, which Xwayland upscales
};

struct XwmEvents {
  std::function<void(wl_client*)> started;                   // Xwayland's own Wayland connection
  std::function<void()> stopped;                             // crashed or exited; all windows are gone
  std::function<void(uint32_t win, uint64_t serial)> associate;  // window <-> xwayland_surface_v1 serial
  std::function<void(uint32_t win)> unmapped, changed;
  std::function<void(std::vector<std::string>)> clipboard;   // an X11 app copied; empty = cleared
  std::function<bool(const std::string& mime, int fd)> sendClipboard;  // write our clipboard to fd and close it; false = refused
};

class Xwm {
 public:
  Xwm();
  ~Xwm();
  Xwm(const Xwm&) = delete;
  Xwm& operator=(const Xwm&) = delete;

  // Reserves a display and listens on it. Xwayland itself starts with the first
  // X11 client. The embedding program must reap child processes.
  bool init(wl_display*, int width, int height, XwmEvents, std::string* err);
  void shutdown();  // give up the display and the connection; safe to call again
  std::string display() const;         // ":2"
  const std::string& authFile() const;  // for XAUTHORITY

  void poll();  // once per frame
  const XWin* find(uint32_t win) const;
  bool sameClient(uint32_t a, uint32_t b) const;
  void focus(uint32_t win);  // 0 = no X11 window has the keyboard
  void raise(uint32_t win);  // above the others, keyboard unchanged
  void close(uint32_t win);
  void offerClipboard(const std::vector<std::string>& mimes);  // a Wayland app copied
  void requestClipboard(const std::string& mime, int fd);      // read the X11 clipboard into fd

  struct Impl;

 private:
  std::unique_ptr<Impl> p;
};

}  // namespace cabin
