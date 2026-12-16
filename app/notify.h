// The desktop's notification service (org.freedesktop.Notifications).
#pragma once
#include <cstdint>
#include <functional>
#include <string>

struct sd_bus;

namespace cabin {

class Notifier {
 public:
  ~Notifier();
  // False when another desktop already provides notifications.
  bool init(std::function<void(const std::string& text, double seconds)> show);
  void poll();

  struct Impl;  // bus callbacks

 private:
  sd_bus* bus_ = nullptr;
  uint32_t next_ = 1;
  std::function<void(const std::string&, double)> show_;
};

}  // namespace cabin
