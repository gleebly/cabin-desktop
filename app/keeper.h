// The shopkeeper of the Bazaar: a low-poly figure of flat facets, each a shade of its own.
// The measurements follow the turnaround sheet the figure was drawn on.
#pragma once
#include "mesh.h"

namespace cabin {

constexpr V3 kKeeper{5.0f, 0, -2.65f};  // where the figure stands, also known to the shader

// On a round board with its middle at the origin, facing +z; 1.87 m up to the top of the cap.
void keeper(Mesh& m);

// How the figure holds itself, handed to the shader as it is: angles in radians, lengths in metres.
struct KeeperPose {
  float yaw = 0, pitch = 0, roll = 0, shut = 0;          // head, and how far the eyes are closed
  float sway = 0, twist = 0, breath = 0, lift = 0;       // body: to the side, around, and the shoulders
  struct Arm { float raise = 0, close = 0, inward = 0, bend = 0; } right, left;
};

// What the figure does while nobody asks for anything: looks at who is there, shifts weight, and
// now and then strokes the beard, sets the cap right, rests a hand on the belt or loosens
// the neck. Whoever comes to the counter gets a wave.
class KeeperIdle {
 public:
  const KeeperPose& at(double t, V3 visitor);  // t in seconds, rising
  bool busy() const { return what_ != Rest; }  // a gesture is under way

 private:
  enum What { Rest, Wave, Beard, Cap, Belt, Neck, What_ };
  void start(What w, double t);
  float any(float lo, float hi);
  KeeperPose pose_;
  What what_ = Rest, last_ = Rest;
  double now_ = 0, since_ = 0, next_ = 4, blink_ = 1, glance_ = 0;
  float length_ = 0, lookYaw_ = 0, lookPitch_ = 0;
  bool leftHand_ = false, known_ = false, greet_ = false;
  uint32_t seed_ = 7;
};

}  // namespace cabin
