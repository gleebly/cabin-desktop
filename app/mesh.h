// Builds triangle meshes from simple shapes. Colours are given as on screen (sRGB).
#pragma once
#include <cstdint>
#include <vector>

#include "vec.h"

namespace cabin {

// Surface looks; the numbers are known to the shader in scene.cpp.
enum Material { kPaint = 0, kPlanks = 1, kWood = 2, kFabric = 3, kRug = 4, kSatin = 5, kLeaf = 6, kGlow = 7, kGrass = 8, kBoards = 9, kGloss = 10, kCard = 11, kFire = 12, kFacet = 13 };

struct Vtx {
  V3 p, n, c;
  float mat, u, v;  // u across the grain, v along it, in metres
};

// What bounced light sees of the room: plain boxes.
struct Blocker {
  V3 c, s, col;  // linear colour
  float glow;
};

class Mesh {
 public:
  std::vector<Vtx> v;
  std::vector<uint32_t> i;
  std::vector<Blocker> blockers;

  void at(V3 origin, float yaw = 0) { o_ = origin, sin_ = std::sin(yaw), cos_ = std::cos(yaw), yaw_ = yaw; }  // for the shapes that follow
  // round: edge radius. puff: how far the faces bulge, for cushions.
  void box(V3 center, V3 size, V3 color, Material m = kPaint, float round = .006f, float puff = 0);
  void tube(V3 a, V3 b, float ra, float rb, V3 color, Material m = kPaint, int sides = 10);
  struct Ring { float r, y; };
  void lathe(V3 base, const std::vector<Ring>& profile, V3 color, Material m, int sides = 20, bool soft = true);
  void ball(V3 c, V3 radii, V3 color, Material m = kPaint, int sides = 16);
  void leaf(V3 base, float dir, float rise, float len, float width, float droop, V3 color, Material m = kLeaf);
  void tri(V3 a, V3 b, V3 c, V3 n, V3 color, Material m);
  void patch(const V3 (&p)[3], const V3 (&n)[3], const V3 (&c)[3], Material m);  // a triangle that blends normals and colours
  Vtx placed(Vtx a) const { a.p = o_ + turn(a.p), a.n = turn(a.n); return a; }  // a finished corner, moved by at()
  void clear() { v.clear(), i.clear(), blockers.clear(); }
  bool block = true;  // whether large boxes also block bounced light

 private:
  uint32_t add(V3 p, V3 n, V3 c, Material m, float u, float w);
  V3 turn(V3 a) const { return {a.x * cos_ + a.z * sin_, a.y, -a.x * sin_ + a.z * cos_}; }
  V3 o_;
  float sin_ = 0, cos_ = 1, yaw_ = 0;
  uint32_t seed_ = 1;
};

V3 toLinear(V3 c);

}  // namespace cabin
