// The coffee table: nine places for apps and a pile for all others, the latest on top.
// Everything on it is running; places and pile can be rearranged freely.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <sys/types.h>

#include "vec.h"

namespace cabin {

struct AppCase {
  std::string name, icon;  // icon: file path, may be empty
  std::vector<std::string> argv;  // what to spawn; empty if a running app opened this window itself
  std::string dir;
  pid_t pid = 0;      // 0: not started
  uint32_t window = 0;  // 0: no window yet
  double exitedAt = -1;
  double goneAt = -1;  // when its window vanished; a replacement may follow
  uint32_t id = 0;     // stays the same when it moves
  // Where its case lies, and the way there: from the shelf, or over the table if flat.
  struct Flight { V3 from; double start = -9; bool flat = false; } flight;
  std::optional<V3> rest;
};

class SlotTable {
 public:
  static constexpr int kPlaces = 9, kPile = kPlaces, kSlots = 64;  // slot kPile is the top of the pile, the rest follows without gaps
  static std::string label(int i) { return i < kPlaces ? std::to_string(i + 1) : "0"; }  // the key for it
  std::array<std::optional<AppCase>, kSlots> slots;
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

  int piled() const {
    int n = 0;
    while (kPile + n < kSlots && slots[size_t(kPile + n)]) ++n;
    return n;
  }
  // Returns the slot: a free place or the top of the pile. -1 if even that is full.
  int place(AppCase c) {
    int i = 0;
    while (i < kPlaces && slots[size_t(i)]) ++i;
    if (i == kPlaces && (i = kPile + piled()) == kSlots) return -1;
    c.id = ++lastId;
    slots[size_t(i)] = std::move(c);
    if (active < 0) active = i;
    return raise(i);
  }

  // Frees a slot. An app from the pile takes over an empty place.
  void remove(int i) {
    slots[size_t(i)].reset();
    for (int& k : onSide) if (k == i) k = -1;
    bool was = active == i;
    if (was) active = -1;
    if (i < kPlaces && piled()) swap(kPile, i), was = was && screenOf(i) == kHidden, active = was ? i : active, i = kPile;
    close(i);
    if (active < 0) nextOnTv(std::min(i, kPlaces));
    settle();
  }

  // Puts an app somewhere else; what lies there goes to where it came from. Onto the
  // pile means on top of it. What each screen shows stays the same.
  void put(int i, int to) {
    if (i < 0 || i >= kSlots || !slots[size_t(i)] || to < 0) return;
    if (to < kPlaces) swap(i, to), close(i);
    else if (i >= kPile) raise(i);
    else if (int end = kPile + piled(); end < kSlots) swap(i, end), raise(end);
  }
  // 0 shows the top of the pile, and then one further down each time.
  bool showPile() {
    int next = typing() >= kPile ? typing() + 1 : kPile;
    return show(next < kPile + piled() ? next : kPile);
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

  uint32_t lastId = 0;

 private:
  void swap(int i, int j) {
    std::swap(slots[size_t(i)], slots[size_t(j)]);
    for (int* k : {&active, &onSide[0], &onSide[1]})
      if (*k == i || *k == j) *k = i + j - *k;
  }
  int raise(int i) {  // to the top of the pile, if it is on it
    for (; i > kPile; --i) swap(i, i - 1);
    return i;
  }
  void close(int i) {  // the gap in the pile
    for (; i >= kPile && i + 1 < kSlots && !slots[size_t(i)] && slots[size_t(i + 1)]; ++i) swap(i, i + 1);
  }
  void nextOnTv(int i) {  // the nearest neighbour that is not on another monitor
    for (int d = 0; d < kSlots && active < 0; ++d)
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
