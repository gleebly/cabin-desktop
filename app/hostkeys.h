// Reads the host compositor's keyboard layout so apps on the TV type the same
// way as apps outside it, custom layouts and live layout switching included.
// Also tells an ordinary mouse from a pointer that only reports positions, such as
// the tablet a virtual machine uses: a locked pointer gets nothing from the latter.
// Lives as long as SDL's connection, so nothing is torn down separately.
#pragma once
#include <cstdint>
#include <string>

struct wl_display;
struct wl_event_queue;
struct wl_keyboard;
struct wl_pointer;
struct wl_proxy;
struct wl_registry;
struct wl_seat;
struct zwp_relative_pointer_manager_v1;
struct zwp_relative_pointer_v1;

namespace cabin {

class HostKeys {
 public:
  void init(wl_display* host);  // SDL's connection; null if the host is not Wayland
  void poll();
  std::string keymap;   // XKB text, empty if unknown
  bool changed = false;  // it is a new one; whoever passes it on sets this back
  uint32_t layout = 0;  // active layout index

  // Lock the pointer only while a mouse is sending movement. Locked, a tablet looks
  // just like an idle mouse, so an idle one is let go and identified again.
  bool canLock() const;
  bool positionsOnly() const { return kind_ == Kind::Positions; }

  struct Impl;  // listener callbacks

 private:
  wl_display* dpy_ = nullptr;
  wl_event_queue* queue_ = nullptr;
  wl_registry* registry_ = nullptr;
  wl_seat* seat_ = nullptr;
  wl_keyboard* kb_ = nullptr;
  wl_pointer* ptr_ = nullptr;
  zwp_relative_pointer_manager_v1* relMan_ = nullptr;
  zwp_relative_pointer_v1* rel_ = nullptr;
  enum class Kind { Unknown, Mouse, Positions } kind_ = Kind::Unknown;
  int moves_ = 0;       // position changes since the last relative movement
  double lastRel_ = 0;  // seconds
};

}  // namespace cabin
