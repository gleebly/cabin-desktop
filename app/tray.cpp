#include "tray.h"

#include <systemd/sd-bus.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace cabin {
namespace {
const char* const kWatcher = "org.kde.StatusNotifierWatcher";
const char* const kItem = "org.kde.StatusNotifierItem";
const char* const kMenu = "com.canonical.dbusmenu";

struct Call {  // what an asynchronous reply refers to
  Tray* tray;
  std::string owner, path;
};
// What a reply refers to lives as long as the wait for it, also if no answer ever comes.
template <class T> void keepFor(sd_bus_slot* s) {
  sd_bus_slot_set_destroy_callback(s, [](void* p) { delete static_cast<T*>(p); });
  sd_bus_slot_set_floating(s, 1);
  sd_bus_slot_unref(s);
}

std::string readStr(sd_bus_message* m, char type) {
  const char* s = "";
  return sd_bus_message_read_basic(m, type, &s) > 0 && s ? s : "";
}
bool readBool(sd_bus_message* m) {
  int b = 0;
  sd_bus_message_read_basic(m, 'b', &b);
  return b;
}
}  // namespace

struct Tray::Impl {
  static int registerItem(sd_bus_message* m, void* d, sd_bus_error*) {
    auto* t = static_cast<Tray*>(d);
    const char* arg = nullptr;
    int r = sd_bus_message_read(m, "s", &arg);
    if (r < 0) return r;
    // Apps pass either a bus name or, the Ayatana way, just an object path.
    std::string owner = sd_bus_message_get_sender(m), path = arg[0] == '/' ? arg : "/StatusNotifierItem";
    if (!t->find(owner, path) && t->items_.size() < 64) {
      TrayItem i;
      i.owner = owner, i.path = path;
      i.serial = ++t->serial_;
      t->items_.push_back(i), t->sort();
      t->refresh(owner, path);
      std::string id = owner + path;
      sd_bus_emit_signal(t->bus_, "/StatusNotifierWatcher", kWatcher, "StatusNotifierItemRegistered", "s", id.c_str());
    }
    return sd_bus_reply_method_return(m, "");
  }
  static int registerHost(sd_bus_message* m, void*, sd_bus_error*) { return sd_bus_reply_method_return(m, ""); }
  static int propItems(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void* d, sd_bus_error*) {
    sd_bus_message_open_container(reply, 'a', "s");
    for (auto& i : static_cast<Tray*>(d)->items_) sd_bus_message_append(reply, "s", (i.owner + i.path).c_str());
    return sd_bus_message_close_container(reply);
  }
  static int propTrue(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) { return sd_bus_message_append(reply, "b", 1); }
  static int propZero(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) { return sd_bus_message_append(reply, "i", 0); }

  static int nameChanged(sd_bus_message* m, void* d, sd_bus_error*) {
    auto* t = static_cast<Tray*>(d);
    const char *name, *from, *to;
    if (sd_bus_message_read(m, "sss", &name, &from, &to) < 0 || *to) return 0;
    for (size_t i = t->items_.size(); i-- > 0;)
      if (t->items_[i].owner == name) {
        std::string id = t->items_[i].owner + t->items_[i].path;
        t->items_.erase(t->items_.begin() + long(i));
        sd_bus_emit_signal(t->bus_, "/StatusNotifierWatcher", kWatcher, "StatusNotifierItemUnregistered", "s", id.c_str());
      }
    return 0;
  }
  static int itemChanged(sd_bus_message* m, void* d, sd_bus_error*) {
    auto* t = static_cast<Tray*>(d);
    const char *s = sd_bus_message_get_sender(m), *p = sd_bus_message_get_path(m);
    if (s && p && t->find(s, p)) t->refresh(s, p);
    return 0;
  }

  static void readPixmaps(sd_bus_message* m, TrayItem& i) {
    i.pix.clear(), i.pixW = i.pixH = 0;
    if (sd_bus_message_enter_container(m, 'a', "(iiay)") <= 0) return;
    while (sd_bus_message_enter_container(m, 'r', "iiay") > 0) {
      int w = 0, h = 0;
      const void* px = nullptr;
      size_t n = 0;
      sd_bus_message_read(m, "ii", &w, &h);
      sd_bus_message_read_array(m, 'y', &px, &n);
      if (w > i.pixW && w <= 512 && h > 0 && h <= 512 && n == size_t(w) * size_t(h) * 4) {
        i.pixW = w, i.pixH = h;
        i.pix.resize(size_t(w) * size_t(h));
        memcpy(i.pix.data(), px, n);
        for (auto& v : i.pix) v = __builtin_bswap32(v);  // network byte order
      }
      sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
  }
  static int gotProps(sd_bus_message* m, void* d, sd_bus_error*) {
    auto* c = static_cast<Call*>(d);
    auto* i = c->tray->find(c->owner, c->path);
    if (!i || sd_bus_message_is_method_error(m, nullptr) || sd_bus_message_enter_container(m, 'a', "{sv}") <= 0) return 0;
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
      std::string k = readStr(m, 's');
      const char* sig = nullptr;
      char type = 0;
      sd_bus_message_peek_type(m, &type, &sig);
      std::string v = sig ? sig : "";
      sd_bus_message_enter_container(m, 'v', v.c_str());
      if (v == "s" && k == "Id") i->id = readStr(m, 's');
      else if (v == "s" && k == "Title") i->title = readStr(m, 's');
      else if (v == "s" && k == "IconName") i->icon = readStr(m, 's');
      else if (v == "s" && k == "IconThemePath") i->iconDir = readStr(m, 's');
      else if (v == "s" && k == "Status") i->passive = readStr(m, 's') == "Passive";
      else if (v == "o" && k == "Menu") i->menu = readStr(m, 'o');
      else if (v == "b" && k == "ItemIsMenu") i->menuOnly = readBool(m);
      else if (v == "a(iiay)" && k == "IconPixmap") readPixmaps(m, *i);
      else sd_bus_message_skip(m, v.c_str());
      sd_bus_message_exit_container(m);
      sd_bus_message_exit_container(m);
    }
    i->serial = ++c->tray->serial_;
    c->tray->sort();
    return 0;
  }
  static int activated(sd_bus_message* m, void* d, sd_bus_error*) {
    auto* c = static_cast<Call*>(d);
    if (!sd_bus_message_is_method_error(m, nullptr)) return 0;
    for (size_t i = 0; i < c->tray->items_.size(); ++i)
      if (auto& t = c->tray->items_[i]; t.owner == c->owner && t.path == c->path) c->tray->openMenu(i);
    return 0;
  }

  // One node: (ia{sv}av). Submenus are flattened to "Parent > Child".
  static void readNode(sd_bus_message* m, const std::string& prefix, std::vector<TrayMenuEntry>& out, int depth) {
    if (sd_bus_message_enter_container(m, 'r', "ia{sv}av") <= 0) return;
    int32_t id = 0;
    std::string label, type;
    bool on = true, visible = true;
    int32_t checked = 0;
    sd_bus_message_read_basic(m, 'i', &id);
    sd_bus_message_enter_container(m, 'a', "{sv}");
    while (sd_bus_message_enter_container(m, 'e', "sv") > 0) {
      std::string k = readStr(m, 's');
      const char* sig = nullptr;
      char ty = 0;
      sd_bus_message_peek_type(m, &ty, &sig);
      std::string v = sig ? sig : "";
      sd_bus_message_enter_container(m, 'v', v.c_str());
      if (v == "s" && k == "label") label = readStr(m, 's');
      else if (v == "s" && k == "type") type = readStr(m, 's');
      else if (v == "b" && k == "enabled") on = readBool(m);
      else if (v == "b" && k == "visible") visible = readBool(m);
      else if (v == "i" && k == "toggle-state") sd_bus_message_read_basic(m, 'i', &checked);
      else sd_bus_message_skip(m, v.c_str());
      sd_bus_message_exit_container(m);
      sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    std::string clean;
    for (size_t i = 0; i < label.size(); ++i) {  // "_Quit" marks a shortcut, "__" is an underscore
      if (label[i] == '_' && i + 1 < label.size() && label[i + 1] != '_') continue;
      if (label[i] == '_') ++i;
      clean += i < label.size() ? label[i] : '_';
    }
    size_t before = out.size();
    bool show = visible && on && type != "separator";
    sd_bus_message_enter_container(m, 'a', "v");
    while (sd_bus_message_enter_container(m, 'v', "(ia{sv}av)") > 0) {
      std::vector<TrayMenuEntry> hidden;
      readNode(m, clean.empty() ? prefix : prefix + clean + " > ", show && depth < 4 ? out : hidden, depth + 1);
      sd_bus_message_exit_container(m);
    }
    sd_bus_message_exit_container(m);
    if (show && !clean.empty() && out.size() == before) out.push_back({id, (checked == 1 ? "✓ " : "") + prefix + clean});
    sd_bus_message_exit_container(m);
  }
  static int gotMenu(sd_bus_message* m, void* d, sd_bus_error*) {
    auto* c = static_cast<Call*>(d);
    auto* i = c->tray->find(c->owner, c->path);
    if (!i || sd_bus_message_is_method_error(m, nullptr)) return 0;
    uint32_t rev;
    std::vector<TrayMenuEntry> out;
    sd_bus_message_read_basic(m, 'u', &rev);
    readNode(m, "", out, 0);
    if (!out.empty() && c->tray->onMenu) c->tray->onMenu(*i, out);
    return 0;
  }

  static int gotStatus(sd_bus_message* m, void* d, sd_bus_error*);
  static int gotNames(sd_bus_message* m, void* d, sd_bus_error*);
};

// Media keys go to the player that is playing, else to the first one.
struct MediaCall {
  sd_bus* bus;
  std::string method, first;
  int open = 0;
  bool sent = false;
  void send(const std::string& name) {
    sent = true;
    sd_bus_call_method_async(bus, nullptr, name.c_str(), "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", method.c_str(), nullptr, nullptr, "");
  }
};
struct StatusCall {
  std::shared_ptr<MediaCall> m;
  std::string name;
};
int Tray::Impl::gotStatus(sd_bus_message* m, void* d, sd_bus_error*) {
  auto* s = static_cast<StatusCall*>(d);
  const char* st = "";
  if (!sd_bus_message_is_method_error(m, nullptr)) sd_bus_message_read(m, "v", "s", &st);
  if (!s->m->sent && !strcmp(st, "Playing")) s->m->send(s->name);
  if (--s->m->open == 0 && !s->m->sent) s->m->send(s->m->first);
  return 0;
}
int Tray::Impl::gotNames(sd_bus_message* m, void* d, sd_bus_error*) {
  auto& mc = static_cast<StatusCall*>(d)->m;
  if (sd_bus_message_is_method_error(m, nullptr) || sd_bus_message_enter_container(m, 'a', "s") <= 0) return 0;
  for (const char* n; sd_bus_message_read(m, "s", &n) > 0;) {
    if (strncmp(n, "org.mpris.MediaPlayer2.", 23)) continue;
    if (mc->first.empty()) mc->first = n;
    sd_bus_slot* s = nullptr;
    auto* c = new StatusCall{mc, n};
    if (sd_bus_call_method_async(mc->bus, &s, n, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get", gotStatus, c, "ss",
                                 "org.mpris.MediaPlayer2.Player", "PlaybackStatus") < 0) { delete c; continue; }
    keepFor<StatusCall>(s);
    ++mc->open;
  }
  return 0;
}

bool Tray::init() {
  static const sd_bus_vtable vt[] = {
      SD_BUS_VTABLE_START(0),
      SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", Impl::registerItem, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", Impl::registerHost, SD_BUS_VTABLE_UNPRIVILEGED),
      SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", Impl::propItems, 0, 0),
      SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", Impl::propTrue, 0, 0),
      SD_BUS_PROPERTY("ProtocolVersion", "i", Impl::propZero, 0, 0),
      SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
      SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
      SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
      SD_BUS_VTABLE_END,
  };
  if (sd_bus_open_user(&bus_) < 0) return false;
  sd_bus_set_method_call_timeout(bus_, 5000000);
  sd_bus_match_signal(bus_, nullptr, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameOwnerChanged", Impl::nameChanged, this);
  sd_bus_match_signal(bus_, nullptr, nullptr, nullptr, kItem, nullptr, Impl::itemChanged, this);
  if (sd_bus_add_object_vtable(bus_, nullptr, "/StatusNotifierWatcher", kWatcher, vt, this) < 0 || sd_bus_request_name(bus_, kWatcher, 0) < 0) return false;  // media keys still work
  sd_bus_emit_signal(bus_, "/StatusNotifierWatcher", kWatcher, "StatusNotifierHostRegistered", "");
  return true;
}

void Tray::poll() {
  for (int i = 0; bus_ && i < 64 && sd_bus_process(bus_, nullptr) > 0; ++i) {}
}
Tray::~Tray() { sd_bus_flush_close_unref(bus_); }

void Tray::sort() { std::stable_partition(items_.begin(), items_.end(), [](auto& i) { return !i.passive; }); }
size_t Tray::shown() const { return size_t(std::count_if(items_.begin(), items_.end(), [](auto& i) { return !i.passive; })); }
TrayItem* Tray::find(const std::string& o, const std::string& p) {
  for (auto& i : items_) if (i.owner == o && i.path == p) return &i;
  return nullptr;
}
void Tray::refresh(const std::string& o, const std::string& p) {
  sd_bus_slot* s = nullptr;
  auto* c = new Call{this, o, p};
  if (sd_bus_call_method_async(bus_, &s, o.c_str(), p.c_str(), "org.freedesktop.DBus.Properties", "GetAll", Impl::gotProps, c, "s", kItem) < 0) { delete c; return; }
  keepFor<Call>(s);
}
void Tray::activate(size_t n) {
  if (n >= items_.size()) return;
  auto& i = items_[n];
  if (i.menuOnly) { openMenu(n); return; }
  sd_bus_slot* s = nullptr;
  auto* c = new Call{this, i.owner, i.path};
  if (sd_bus_call_method_async(bus_, &s, i.owner.c_str(), i.path.c_str(), kItem, "Activate", Impl::activated, c, "ii", 0, 0) < 0) { delete c; return; }
  keepFor<Call>(s);
}
void Tray::openMenu(size_t n) {
  if (n >= items_.size() || items_[n].menu.empty()) return;
  auto& i = items_[n];
  // Some apps fill the menu only when told it is about to be shown.
  sd_bus_call_method_async(bus_, nullptr, i.owner.c_str(), i.menu.c_str(), kMenu, "AboutToShow", nullptr, nullptr, "i", 0);
  sd_bus_slot* s = nullptr;
  auto* c = new Call{this, i.owner, i.path};
  if (sd_bus_call_method_async(bus_, &s, i.owner.c_str(), i.menu.c_str(), kMenu, "GetLayout", Impl::gotMenu, c, "iias", 0, -1, 0) < 0) { delete c; return; }
  keepFor<Call>(s);
}
void Tray::pickMenu(const std::string& owner, const std::string& menu, int32_t entry) {
  sd_bus_call_method_async(bus_, nullptr, owner.c_str(), menu.c_str(), kMenu, "Event", nullptr, nullptr, "isvu", entry, "clicked", "i", 0, 0u);
}
void Tray::media(const std::string& method) {
  if (!bus_) return;
  sd_bus_slot* s = nullptr;
  auto* c = new StatusCall{std::make_shared<MediaCall>(MediaCall{bus_, method, ""}), ""};
  if (sd_bus_call_method_async(bus_, &s, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames", Impl::gotNames, c, "") < 0) { delete c; return; }
  keepFor<StatusCall>(s);
}

}  // namespace cabin
