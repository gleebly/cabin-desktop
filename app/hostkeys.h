// Reads the host compositor's keyboard layout so apps on the TV type the same
// way as apps outside it, custom layouts and live layout switching included.
// Lives as long as SDL's connection, so nothing is torn down separately.
#pragma once
#include <cstdint>
#include <string>

struct wl_display;
struct wl_event_queue;
struct wl_keyboard;
struct wl_proxy;
struct wl_registry;
struct wl_seat;

namespace cabin {

class HostKeys {
 public:
  void init(wl_display* host);  // SDL's connection; null if the host is not Wayland
  void poll();
  std::string keymap;   // XKB text, empty if unknown
  uint32_t layout = 0;  // active layout index

  struct Impl;  // listener callbacks

 private:
  wl_display* dpy_ = nullptr;
  wl_event_queue* queue_ = nullptr;
  wl_registry* registry_ = nullptr;
  wl_seat* seat_ = nullptr;
  wl_keyboard* kb_ = nullptr;
};

}  // namespace cabin
