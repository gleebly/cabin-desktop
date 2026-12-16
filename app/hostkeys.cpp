#include "hostkeys.h"

#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include <cstring>

namespace cabin {

struct HostKeys::Impl {
  static void global(void* d, wl_registry* r, uint32_t name, const char* iface, uint32_t) {
    auto* k = static_cast<HostKeys*>(d);
    if (!k->seat_ && !strcmp(iface, "wl_seat")) k->seat_ = static_cast<wl_seat*>(wl_registry_bind(r, name, &wl_seat_interface, 1));
  }
  static void keymap(void* d, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
    auto* k = static_cast<HostKeys*>(d);
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size) {
      void* m = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
      if (m != MAP_FAILED) {
        auto* s = static_cast<const char*>(m);
        k->keymap.assign(s, strnlen(s, size));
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
  kb_ = wl_seat_get_keyboard(seat_);
  static const wl_keyboard_listener kl = {
      Impl::keymap,
      [](void*, wl_keyboard*, uint32_t, wl_surface*, wl_array*) {},
      [](void*, wl_keyboard*, uint32_t, wl_surface*) {},
      [](void*, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t) {},
      [](void* d, wl_keyboard*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t group) { static_cast<HostKeys*>(d)->layout = group; },
      nullptr,  // repeat_info: never sent to version 1
  };
  wl_keyboard_add_listener(kb_, &kl, this);
  wl_display_roundtrip_queue(host, queue_);
}

void HostKeys::poll() {
  if (queue_) wl_display_dispatch_queue_pending(dpy_, queue_);
}

}  // namespace cabin
