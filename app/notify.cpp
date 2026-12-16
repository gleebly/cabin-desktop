#include "notify.h"

#include <systemd/sd-bus.h>

#include <algorithm>

#include "words.h"

namespace cabin {

struct Notifier::Impl {
  static int notify(sd_bus_message* m, void* d, sd_bus_error*) {
    auto* n = static_cast<Notifier*>(d);
    const char *app, *icon, *summary, *body;
    uint32_t replaces;
    int32_t timeout;
    int r = sd_bus_message_read(m, "susss", &app, &replaces, &icon, &summary, &body);
    if (r >= 0) r = sd_bus_message_skip(m, "asa{sv}");
    if (r >= 0) r = sd_bus_message_read(m, "i", &timeout);
    if (r < 0) return r;
    std::string text = oneLine(summary), b = plainText(body);  // only the body may carry markup
    if (!b.empty()) text += ": " + b;
    n->show_(shorten(text, 140), timeout > 0 ? std::clamp(timeout / 1000.0, 2.0, 15.0) : 6);
    return sd_bus_reply_method_return(m, "u", replaces ? replaces : n->next_++);
  }
  static int caps(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, "as", 1, "body"); }
  static int close(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, ""); }
  static int info(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, "ssss", "Cabin", "cabin", "0.2", "1.2"); }
};

bool Notifier::init(std::function<void(const std::string&, double)> show) {
  static const sd_bus_vtable vt[] = {
      SD_BUS_VTABLE_START(0),
      SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", Impl::notify, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_METHOD("GetCapabilities", "", "as", Impl::caps, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_METHOD("CloseNotification", "u", "", Impl::close, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_METHOD("GetServerInformation", "", "ssss", Impl::info, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
      SD_BUS_SIGNAL("ActionInvoked", "us", 0),
      SD_BUS_VTABLE_END,
  };
  show_ = std::move(show);
  const char* name = "org.freedesktop.Notifications";
  if (sd_bus_open_user(&bus_) >= 0 && sd_bus_add_object_vtable(bus_, nullptr, "/org/freedesktop/Notifications", name, vt, this) >= 0 &&
      sd_bus_request_name(bus_, name, 0) >= 0)
    return true;
  sd_bus_unref(bus_);
  bus_ = nullptr;
  return false;
}

void Notifier::poll() {
  for (int i = 0; bus_ && i < 32 && sd_bus_process(bus_, nullptr) > 0; ++i) {}
}

Notifier::~Notifier() { sd_bus_flush_close_unref(bus_); }

}  // namespace cabin
