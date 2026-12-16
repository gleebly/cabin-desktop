#include "hostkeys.h"

#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include <chrono>
#include <cstring>
#include <utility>

#include "relative-pointer-unstable-v1-client.h"

namespace cabin {
static double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct HostKeys::Impl {
  static void global(void* d, wl_registry* r, uint32_t name, const char* iface, uint32_t) {
    auto* k = static_cast<HostKeys*>(d);
    if (!k->seat_ && !strcmp(iface, "wl_seat")) k->seat_ = static_cast<wl_seat*>(wl_registry_bind(r, name, &wl_seat_interface, 1));
    if (!k->relMan_ && !strcmp(iface, "zwp_relative_pointer_manager_v1"))
      k->relMan_ = static_cast<zwp_relative_pointer_manager_v1*>(wl_registry_bind(r, name, &zwp_relative_pointer_manager_v1_interface, 1));
  }
  // The pointer and the keyboard can come and go: USB ones, or KWin still starting up.
  static void capabilities(void* d, wl_seat* s, uint32_t caps) {
    auto* k = static_cast<HostKeys*>(d);
    bool keys = caps & WL_SEAT_CAPABILITY_KEYBOARD;
    if (keys && !k->kb_) {
      static const wl_keyboard_listener kl = {
          Impl::keymap,
          [](void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {},
          [](void*, wl_keyboard*, uint32_t, wl_surface*) {},
          [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t) {},
          [](void* d, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t group) { static_cast<HostKeys*>(d)->layout = group; },
          nullptr,  // repeat_info: never sent to version 1
      };
      k->kb_ = wl_seat_get_keyboard(s);
      wl_keyboard_add_listener(k->kb_, &kl, k);
    } else if (!keys && k->kb_) {
      wl_keyboard_destroy(k->kb_);
      k->kb_ = nullptr;
    }
    bool has = caps & WL_SEAT_CAPABILITY_POINTER;
    if (has && !k->ptr_ && k->relMan_) {
      static const wl_pointer_listener pl = {
          [](void*, wl_pointer*, uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t) {},
          [](void*, wl_pointer*, uint32_t, wl_surface*) {},
          [](void* d2, wl_pointer*, uint32_t, wl_fixed_t, wl_fixed_t) {
            auto* q = static_cast<HostKeys*>(d2);
            if (++q->moves_ >= 3) q->kind_ = Kind::Positions;  // a mouse resets the count each time
          },
          [](void*, wl_pointer*, uint32_t, uint32_t, uint32_t, uint32_t) {},
          [](void*, wl_pointer*, uint32_t, uint32_t, wl_fixed_t) {},
          nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,  // never sent to version 1
      };
      static const zwp_relative_pointer_v1_listener rl = {
          [](void* d2, zwp_relative_pointer_v1*, uint32_t, uint32_t, wl_fixed_t, wl_fixed_t, wl_fixed_t dx, wl_fixed_t dy) {
            auto* q = static_cast<HostKeys*>(d2);
            if (!dx && !dy) return;
            q->kind_ = Kind::Mouse;
            q->moves_ = 0;
            q->lastRel_ = seconds();
          },
      };
      k->ptr_ = wl_seat_get_pointer(s);
      wl_pointer_add_listener(k->ptr_, &pl, k);
      k->rel_ = zwp_relative_pointer_manager_v1_get_relative_pointer(k->relMan_, k->ptr_);
      zwp_relative_pointer_v1_add_listener(k->rel_, &rl, k);
    } else if (!has && k->ptr_) {
      zwp_relative_pointer_v1_destroy(k->rel_);
      wl_pointer_destroy(k->ptr_);
      k->rel_ = nullptr, k->ptr_ = nullptr, k->moves_ = 0;  // most likely the same kind when it returns
    }
  }
  static void keymap(void* d, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
    auto* k = static_cast<HostKeys*>(d);
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size) {
      void* m = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
      if (m != MAP_FAILED) {
        auto* s = static_cast<const char*>(m);
        std::string text(s, strnlen(s, size));
        if (text != k->keymap) k->keymap = std::move(text), k->changed = true;
        munmap(m, size);
      }
    }
    close(fd);
  }
};

void HostKeys::init(wl_display* host) {
  if (!host) return;
  dpy_ = host;
  queue_ = wl_display_create_queue(host);  // separate from SDL's, so neither steals events
  auto* wrapped = static_cast<wl_display*>(wl_proxy_create_wrapper(host));
  wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapped), queue_);
  registry_ = wl_display_get_registry(wrapped);
  wl_proxy_wrapper_destroy(wrapped);
  static const wl_registry_listener rl = {Impl::global, [](void*, wl_registry*, uint32_t) {}};
  wl_registry_add_listener(registry_, &rl, this);
  wl_display_roundtrip_queue(host, queue_);
  if (!seat_) return;
  static const wl_seat_listener sl = {Impl::capabilities, nullptr};
  wl_seat_add_listener(seat_, &sl, this);
  wl_display_roundtrip_queue(host, queue_);  // what the seat has
  wl_display_roundtrip_queue(host, queue_);  // and the keyboard's layout
  changed = false;
}

bool HostKeys::canLock() const { return !relMan_ || (kind_ == Kind::Mouse && seconds() - lastRel_ < 2); }

void HostKeys::poll() {
  if (queue_) wl_display_dispatch_queue_pending(dpy_, queue_);
}

}  // namespace cabin
