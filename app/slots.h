// The coffee table: five slots for running apps plus a first-in-first-out waiting pile.
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>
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

  // Screens: -1 the monitor on the left, 0 the TV, 1 the monitor on the right. An app
  // put on a side stays there until it is moved or closed; an empty side shows the room.
  static constexpr int kHidden = 9;
  std::array<bool, 2> sides{};         // which side monitors there are
  std::array<int, 2> onSide{-1, -1};   // their slots
  int at = 0;                          // the screen with the keyboard

  int on(int screen) const { return screen ? onSide[screen > 0] : active; }
  int typing() const { return on(at); }
  int screenOf(int i) const { return i < 0 ? kHidden : i == onSide[0] ? -1 : i == onSide[1] ? 1 : i == active ? 0 : kHidden; }
  bool anyShown() const { return active >= 0 || onSide[0] >= 0 || onSide[1] >= 0; }

  // Moves the app in use one monitor over. Onto a taken side the two swap; back on the
  // TV it takes the place of what was there. False if there is no monitor that way.
  bool move(int dir) {
    int i = typing(), to = at + dir;
    if (i < 0 || to < -1 || to > 1 || (to && !sides[to > 0])) return false;
    if (to) {
      int other = std::exchange(onSide[to > 0], i);
      active = other;
      if (active < 0) nextOnTv(i);
    } else {
      onSide[at > 0] = -1, active = i;
    }
    at = to;
    return true;
  }
  void setSides(std::array<bool, 2> have) {
    sides = have;
    for (size_t k = 0; k < 2; ++k)
      if (!have[k] && onSide[k] >= 0) {
        int i = std::exchange(onSide[k], -1);
        if (active < 0) active = i;
      }
    settle();
  }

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
    for (int& k : onSide) if (k == i) k = -1;
    bool promoted = !waiting.empty();
    if (promoted) {
      slots[i] = std::move(waiting.front());
      waiting.pop_front();
      if (active < 0) active = i;
    } else if (active == i) {
      active = -1;
      nextOnTv(i);
    }
    settle();
    return promoted;
  }

  bool show(int i) {
    if (i < 0 || i >= kSlots || !slots[i]) return false;
    at = screenOf(i);
    if (at == kHidden) at = 0, active = i;
    return true;
  }
  template <class F> int find(F f) const {
    for (int i = 0; i < kSlots; ++i) if (slots[i] && f(*slots[i])) return i;
    return -1;
  }
  uint32_t activeWindow() const { return active >= 0 && slots[active] ? slots[active]->window : 0; }
  uint32_t windowOn(int screen) const { int i = on(screen); return i >= 0 && slots[i] ? slots[i]->window : 0; }

 private:
  void nextOnTv(int i) {  // the nearest neighbour that is not on another monitor
    for (int d = 1; d < kSlots && active < 0; ++d)
      for (int j : {i - d, i + d})
        if (j >= 0 && j < kSlots && slots[j] && screenOf(j) == kHidden) { active = j; break; }
  }
  void settle() {  // the keyboard belongs where an app is
    if (typing() >= 0) return;
    at = 0;
    for (int k : {-1, 1}) if (active < 0 && on(k) >= 0) at = k;
  }
};

}  // namespace cabin
