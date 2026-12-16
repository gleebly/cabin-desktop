#include "monitors.h"

#include <wayland-client.h>

#include <cstring>
#include <list>
#include <string>

#include "kde-output-order-v1-client.h"

namespace cabin {
namespace {
struct Output { wl_output* o; std::string name; int x = 0, y = 0; };
struct Found {
  std::list<Output> outputs;  // a list: listeners keep pointers into it
  kde_output_order_v1* order = nullptr;
  std::string first;
};

void global(void* d, wl_registry* r, uint32_t name, const char* iface, uint32_t version) {
  auto* f = static_cast<Found*>(d);
  if (!strcmp(iface, "wl_output") && version >= 4) {
    static const wl_output_listener ol = {
        [](void* d2, wl_output*, int32_t x, int32_t y, int32_t, int32_t, int32_t, const char*, const char*, int32_t) {
          auto* o = static_cast<Output*>(d2);
          o->x = x, o->y = y;
        },
        [](void*, wl_output*, uint32_t, int32_t, int32_t, int32_t) {},
        [](void*, wl_output*) {},
        [](void*, wl_output*, int32_t) {},
        [](void* d2, wl_output*, const char* n) { static_cast<Output*>(d2)->name = n; },
        [](void*, wl_output*, const char*) {},
    };
    auto& o = f->outputs.emplace_back(Output{static_cast<wl_output*>(wl_registry_bind(r, name, &wl_output_interface, 4)), {}});
    wl_output_add_listener(o.o, &ol, &o);
  } else if (!f->order && !strcmp(iface, "kde_output_order_v1")) {
    static const kde_output_order_v1_listener kl = {
        [](void* d2, kde_output_order_v1*, const char* n) {
          auto* g = static_cast<Found*>(d2);
          if (g->first.empty()) g->first = n;
        },
        [](void*, kde_output_order_v1*) {},
    };
    f->order = static_cast<kde_output_order_v1*>(wl_registry_bind(r, name, &kde_output_order_v1_interface, 1));
    kde_output_order_v1_add_listener(f->order, &kl, f);
  }
}
}  // namespace

bool primaryMonitor(wl_display* host, int* x, int* y) {
  if (!host) return false;
  Found f;
  wl_event_queue* queue = wl_display_create_queue(host);  // separate from SDL's, so neither steals events
  auto* wrapped = static_cast<wl_display*>(wl_proxy_create_wrapper(host));
  wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(wrapped), queue);
  wl_registry* registry = wl_display_get_registry(wrapped);
  wl_proxy_wrapper_destroy(wrapped);
  static const wl_registry_listener rl = {global, [](void*, wl_registry*, uint32_t) {}};
  wl_registry_add_listener(registry, &rl, &f);
  wl_display_roundtrip_queue(host, queue);  // what there is
  wl_display_roundtrip_queue(host, queue);  // and its details

  bool ok = false;
  for (auto& o : f.outputs) {
    if (!ok && !f.first.empty() && o.name == f.first) *x = o.x, *y = o.y, ok = true;
    wl_output_release(o.o);
  }
  if (f.order) kde_output_order_v1_destroy(f.order);
  wl_registry_destroy(registry);
  wl_event_queue_destroy(queue);
  return ok;
}

}  // namespace cabin
