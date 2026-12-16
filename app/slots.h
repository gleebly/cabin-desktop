// The coffee table: five slots for running apps plus a first-in-first-out waiting pile.
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>
#include <sys/types.h>

namespace cabin {

struct AppCase {
  std::string name, icon;  // icon: file path, may be empty
  std::vector<std::string> argv;  // what to spawn; empty if a running app opened this window itself
  std::string dir;
  pid_t pid = 0;      // 0: not started
  uint32_t window = 0;  // 0: no window yet
  double exitedAt = -1;
  double goneAt = -1;  // when its window vanished; a replacement may follow
};

class SlotTable {
 public:
  static constexpr int kSlots = 5;
  std::array<std::optional<AppCase>, kSlots> slots;
  std::deque<AppCase> waiting;
  int active = -1;  // slot shown on the TV

  // Returns the slot, or -1 if the table is full and the case went to the waiting pile.
  int place(AppCase c) {
    for (int i = 0; i < kSlots; ++i)
      if (!slots[i]) {
        slots[i] = std::move(c);
        if (active < 0) active = i;
        return i;
      }
    waiting.push_back(std::move(c));
    return -1;
  }

  // Frees a slot and promotes the oldest waiting case into it. Returns true if
  // something was promoted; the caller starts it when its pid is still 0.
  bool remove(int i) {
    slots[i].reset();
    bool promoted = !waiting.empty();
    if (promoted) {
      slots[i] = std::move(waiting.front());
      waiting.pop_front();
    }
    if (active == i && !promoted) {
      active = -1;
      for (int d = 1; d < kSlots && active < 0; ++d)  // nearest neighbour takes the TV
        for (int j : {i - d, i + d})
          if (j >= 0 && j < kSlots && slots[j]) { active = j; break; }
    }
    return promoted;
  }

  bool show(int i) {
    if (i < 0 || i >= kSlots || !slots[i]) return false;
    active = i;
    return true;
  }
  template <class F> int find(F f) const {
    for (int i = 0; i < kSlots; ++i) if (slots[i] && f(*slots[i])) return i;
    return -1;
  }
  uint32_t activeWindow() const { return active >= 0 && slots[active] ? slots[active]->window : 0; }
};

}  // namespace cabin
