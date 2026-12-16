// Walk / Focus / Fullscreen state machine. Pure logic: no SDL, GL or Wayland.
#pragma once
#include <algorithm>

namespace cabin {

enum class Mode { Walk, Focus, Full };
enum class Key { Other, E, F, Escape, Digit };  // only keys the shell cares about

struct KeyPress {
  Key key = Key::Other;
  int digit = 0;  // 1 to 9, or 10 for the 0 key, when key == Digit
  bool ctrl = false, super = false;
};

enum class Verdict {
  World,    // the room handles it
  App,      // forward to the focused Wayland client
  Consumed, // shell shortcut or input during a camera move
  Slot,     // switch the TV to KeyPress::digit
};

class ModeMachine {
 public:
  // bareF: plain F toggles fullscreen while focused, so apps can never receive "f".
  explicit ModeMachine(bool bareF = false) : bareF_(bareF) {}

  Mode mode() const { return mode_; }
  // 0 = first-person camera, 1 = framed TV, 2 = TV flush with the monitor.
  float blend() const { return blend_; }
  float target() const { return mode_ == Mode::Walk ? 0.f : mode_ == Mode::Focus ? 1.f : 2.f; }
  bool settled() const { return blend_ == target(); }
  // Clients get input once the camera has arrived. Leaving takes it away at once.
  bool appHasInput() const { return mode_ != Mode::Walk && blend_ >= 1.f; }

  Verdict press(const KeyPress& k, bool lookingAtTv) {
    if (mode_ == Mode::Walk) {
      if (lookingAtTv && !k.ctrl && !k.super && (k.key == Key::E || k.key == Key::F)) {
        mode_ = k.key == Key::E ? Mode::Focus : Mode::Full;
        return Verdict::Consumed;
      }
      return Verdict::World;
    }
    if (k.ctrl && k.key == Key::Escape) {
      mode_ = Mode::Walk;
      return Verdict::Consumed;
    }
    if (k.ctrl && !k.super && k.key == Key::Digit) return Verdict::Slot;
    if (k.key == Key::F && !k.ctrl && (k.super || bareF_)) {
      mode_ = mode_ == Mode::Full ? Mode::Focus : Mode::Full;
      return Verdict::Consumed;
    }
    return appHasInput() ? Verdict::App : Verdict::Consumed;
  }

  void leave() { mode_ = Mode::Walk; }

  void tick(float dt) {
    float step = dt / 0.45f, t = target();  // seconds per camera move
    blend_ = blend_ < t ? std::min(t, blend_ + step) : std::max(t, blend_ - step);
  }

 private:
  Mode mode_ = Mode::Walk;
  float blend_ = 0;
  bool bareF_;
};

}  // namespace cabin
