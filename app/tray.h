// System tray (StatusNotifierItem, with D-Bus menus) and media player control.
// Everything is asynchronous: an app that hangs must not freeze the room.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct sd_bus;
struct sd_bus_message;

namespace cabin {

struct TrayItem {
  std::string owner, path;  // D-Bus address
  std::string id, title, icon, iconDir, menu;
  bool menuOnly = false, passive = false;
  int pixW = 0, pixH = 0;
  std::vector<uint32_t> pix;  // ARGB, straight alpha; used when there is no icon name
  uint32_t serial = 0;        // changes with the content
  const std::string& name() const { return title.empty() ? id : title; }
};

struct TrayMenuEntry {
  int32_t id;
  std::string label;
};

class Tray {
 public:
  ~Tray();
  bool init();  // false when another desktop already runs the tray
  void poll();
  const std::vector<TrayItem>& items() const { return items_; }  // those that want to be seen come first
  size_t shown() const;                                          // that many
  void activate(size_t i);  // like a left click; apps without one get their menu
  void openMenu(size_t i);  // answers through onMenu
  void pickMenu(const std::string& owner, const std::string& menu, int32_t entry);
  std::function<void(const TrayItem&, std::vector<TrayMenuEntry>)> onMenu;

  void media(const std::string& method);  // PlayPause, Next, Previous on the running player

  struct Impl;  // bus callbacks

 private:
  void sort();
  TrayItem* find(const std::string& owner, const std::string& path);
  void refresh(const std::string& owner, const std::string& path);
  sd_bus* bus_ = nullptr;
  std::vector<TrayItem> items_;
  uint32_t serial_ = 0;
};

}  // namespace cabin
