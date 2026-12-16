#include "room.h"

#include "keeper.h"

#include <algorithm>

namespace cabin {
namespace {

constexpr V3 kWall{.93f, .91f, .88f}, kTrim{.96f, .95f, .93f}, kSofa{.86f, .82f, .75f}, kSteel{.80f, .81f, .83f}, kIron{.16f, .16f, .17f};
constexpr float kPi = 3.14159265f;
constexpr V3 kStove{-5.96f, 0, -3.44f};

struct Dice {  // small repeatable random numbers
  uint32_t s;
  float operator()() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.f; }
  float operator()(float a, float b) { return a + (b - a) * (*this)(); }
};

void pot(Mesh& m, float x, float y, float z, float r, float h, V3 c) {
  m.lathe({x, y, z}, {{r * .70f, 0}, {r * .95f, h * .45f}, {r, h * .95f}, {r, h}, {r * .88f, h}, {r * .86f, h * .86f}}, c, kGloss, 28);
  m.lathe({x, y, z}, {{r * .87f, h * .87f}, {0, h * .90f}}, {.20f, .14f, .10f}, kPaint, 20);
}
void broadPlant(Mesh& m, float x, float y, float z, float size, uint32_t seed) {
  Dice d{seed};
  for (int k = 0; k < 17; ++k) {
    float a = float(k) * 2.4f + d(-.2f, .2f), up = float(k) / 17;
    V3 base{x + std::cos(a) * .02f, y + up * size * .45f, z + std::sin(a) * .02f};
    float stem = size * d(.20f, .34f) * (1.15f - up * .5f), rise = mix(.75f, 1.35f, up);
    V3 tip = base + V3{std::cos(a) * std::cos(rise) * stem, std::sin(rise) * stem, std::sin(a) * std::cos(rise) * stem};
    m.tube(base, tip, .007f, .005f, {.36f, .46f, .22f}, kLeaf, 5);
    m.leaf(tip, a, rise * .75f, size * d(.36f, .50f), size * d(.085f, .115f), d(1.1f, 1.7f), {d(.20f, .30f), d(.46f, .58f), d(.22f, .28f)});
  }
  m.tube({x, y, z}, {x, y + size * .5f, z}, .014f, .008f, {.38f, .36f, .20f}, kPaint, 6);
}
void fern(Mesh& m, float x, float y, float z, float size, uint32_t seed) {
  Dice d{seed};
  for (int k = 0; k < 34; ++k) m.leaf({x, y, z}, d(0, 2 * kPi), d(.7f, 1.45f), size * d(.6f, 1), size * .05f, d(1.2f, 2.4f), {d(.28f, .42f), d(.52f, .66f), d(.20f, .30f)});
}
void bamboo(Mesh& m, float x, float y, float z, float h, uint32_t seed) {
  Dice d{seed};
  for (int k = 0; k < 9; ++k) {
    V3 a{x + d(-.13f, .13f), y, z + d(-.13f, .13f)}, b = a + V3{d(-.25f, .25f), h * d(.7f, 1), d(-.2f, .2f)};
    m.tube(a, b, .011f, .006f, {.55f, .66f, .30f}, kGloss, 6);
    for (int l = 0; l < 13; ++l) {
      V3 p = mix(a, b, d(.3f, 1));
      m.leaf(p, d(0, 2 * kPi), d(-.1f, .8f), d(.18f, .32f), .013f, 1.5f, {d(.42f, .58f), d(.62f, .74f), d(.26f, .34f)});
    }
  }
}
void succulent(Mesh& m, float x, float y, float z, float s) {
  pot(m, x, y, z, s * .5f, s * .75f, {.90f, .89f, .86f});
  for (int k = 0; k < 14; ++k) m.leaf({x, y + s * .62f, z}, float(k) * 2.4f, mix(.4f, 1.4f, float(k) / 14), s * .85f, s * .10f, .3f, {.36f, .58f, .36f});
}
void mug(Mesh& m, float x, float y, float z, V3 c) {
  m.lathe({x, y, z}, {{.030f, 0}, {.037f, .006f}, {.038f, .088f}, {.034f, .088f}, {.033f, .07f}}, c, kGloss, 24);
  m.lathe({x, y, z}, {{.034f, .072f}, {0, .072f}}, {.20f, .11f, .06f}, kGloss, 20);
  for (int k = 0; k < 8; ++k) {
    float a = -1.3f + float(k) * .325f, b = a + .325f;
    m.tube({x + .036f + std::cos(a) * .024f, y + .045f + std::sin(a) * .026f, z}, {x + .036f + std::cos(b) * .024f, y + .045f + std::sin(b) * .026f, z}, .005f, .005f, c, kGloss, 6);
  }
}
void pillow(Mesh& m, V3 c, float yaw, V3 col) {
  m.at(c, yaw);
  m.box({0, 0, 0}, {.42f, .42f, .09f}, col, kFabric, .04f, .055f);
  m.at({});
}

void shell(Mesh& m) {
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kPaint, float r = .004f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  // Floor around the pit, with two steps down into it
  b(-4.65f, -.25f, .1f, 3.7f, .5f, 8.2f, kOak, kPlanks, 0), b(4.65f, -.25f, .1f, 3.7f, .5f, 8.2f, kOak, kPlanks, 0);
  b(0, -.25f, -2.95f, 5.6f, .5f, 2.1f, kOak, kPlanks, 0), b(0, -.25f, 3.15f, 5.6f, .5f, 2.1f, kOak, kPlanks, 0);
  b(0, -.61f, .1f, 4.9f, .5f, 3.3f, kOak, kPlanks, 0);
  for (float z : {-1.725f, 1.925f}) b(0, -.34f, z, 5.6f, .32f, .35f, kDark * 1.1f, kWood, .012f);
  for (float x : {-2.625f, 2.625f}) b(x, -.34f, .1f, .35f, .32f, 3.3f, kDark * 1.1f, kWood, .012f);
  for (float z : {-1.91f, 2.11f}) b(0, -.012f, z, 5.84f, .05f, .12f, kDark, kWood, .012f);
  for (float x : {-2.86f, 2.86f}) b(x, -.012f, .1f, .12f, .05f, 3.9f, kDark, kWood, .012f);

  // Walls around the patio doors, the entrance and the window
  auto wallZ = [&](float z, float x0, float x1) { b((x0 + x1) / 2, kCeil / 2, z, x1 - x0, kCeil, .2f, kWall, kPaint, 0); };
  wallZ(kZ0 - .1f, kX0, -5.3f), wallZ(kZ0 - .1f, -3.1f, kX1), wallZ(kZ1 + .1f, kX0, -4.7f), wallZ(kZ1 + .1f, -3.1f, kX1);
  b(-4.2f, 2.6f, kZ0 - .1f, 2.2f, .6f, .2f, kWall, kPaint, 0), b(-3.9f, 2.6f, kZ1 + .1f, 1.6f, .6f, .2f, kWall, kPaint, 0);
  b(kX0 - .1f, kCeil / 2, .1f, .2f, kCeil, 8.6f, kWall, kPaint, 0);
  constexpr float w0 = -1.3f, w1 = -.1f, wy0 = .95f, wy1 = 2.2f;  // window
  b(kX1 + .1f, kCeil / 2, (w0 - 4.2f) / 2, .2f, kCeil, w0 + 4.2f, kWall, kPaint, 0), b(kX1 + .1f, kCeil / 2, (w1 + 4.4f) / 2, .2f, kCeil, 4.4f - w1, kWall, kPaint, 0);
  b(kX1 + .1f, wy0 / 2, (w0 + w1) / 2, .2f, wy0, w1 - w0, kWall, kPaint, 0), b(kX1 + .1f, (wy1 + kCeil) / 2, (w0 + w1) / 2, .2f, kCeil - wy1, w1 - w0, kWall, kPaint, 0);
  for (float z : {w0 + .03f, (w0 + w1) / 2, w1 - .03f}) b(kX1 + .12f, (wy0 + wy1) / 2, z, .06f, wy1 - wy0, .05f, kIron, kSatin);
  for (float y : {wy0 + .03f, (wy0 + wy1) / 2, wy1 - .03f}) b(kX1 + .12f, y, (w0 + w1) / 2, .06f, .05f, w1 - w0, kIron, kSatin);
  b(kX1 - .03f, wy0 - .02f, (w0 + w1) / 2, .26f, .04f, w1 - w0 + .16f, kTrim, kGloss, .008f);
  succulent(m, kX1 - .04f, wy0, w0 + .25f, .11f), succulent(m, kX1 - .04f, wy0, w1 - .28f, .09f);

  // Boarded ceiling with beams, and a skylight over the pit
  constexpr float sx = 1.0f, s0 = -1.75f, s1 = -.35f;
  V3 pine{.93f, .89f, .82f};  // whitewashed
  b((-6.7f - sx) / 2, kCeil + .05f, .1f, 6.7f - sx, .1f, 8.6f, pine, kPlanks, 0), b((6.7f + sx) / 2, kCeil + .05f, .1f, 6.7f - sx, .1f, 8.6f, pine, kPlanks, 0);
  b(0, kCeil + .05f, (-4.2f + s0) / 2, 2 * sx, .1f, s0 + 4.2f, pine, kPlanks, 0), b(0, kCeil + .05f, (4.4f + s1) / 2, 2 * sx, .1f, 4.4f - s1, pine, kPlanks, 0);
  for (float x : {-sx - .04f, sx + .04f}) b(x, kCeil + .22f, (s0 + s1) / 2, .08f, .46f, s1 - s0 + .16f, kTrim);
  for (float z : {s0 - .04f, s1 + .04f}) b(0, kCeil + .22f, z, 2 * sx, .46f, .08f, kTrim);
  for (float x : {-.34f, .34f}) b(x, kCeil + .4f, (s0 + s1) / 2, .04f, .04f, s1 - s0, kIron, kSatin);
  for (float z : {-2.6f, .1f, 2.8f}) b(0, kCeil - .09f, z, 13, .20f, .18f, kDark, kWood, .014f);

  // Skirting
  auto skirtZ = [&](float z, float x0, float x1) { b((x0 + x1) / 2, .055f, z, x1 - x0, .11f, .025f, kTrim); };
  skirtZ(kZ0 + .012f, kX0, -5.35f), skirtZ(kZ0 + .012f, -3.05f, -2.75f), skirtZ(kZ0 + .012f, 2.75f, 3.5f), skirtZ(kZ1 - .012f, kX0, -4.75f), skirtZ(kZ1 - .012f, -3.05f, kX1);
  b(kX1 - .012f, .055f, -.7f, .025f, .11f, 1.7f, kTrim);

  // Patio door: the frame with its two tracks, and the panel that stays. arrange() adds the other.
  for (float x : {-5.285f, -3.115f}) b(x, 1.15f, kPatio.z, .035f, 2.3f, .15f, kIron, kSatin);
  b(-4.2f, 2.285f, kPatio.z, 2.2f, .04f, .15f, kIron, kSatin), b(-4.2f, .008f, kPatio.z, 2.2f, .022f, .15f, kIron, kSatin);
  patioLeaf(m, leafAt(1) - V3{.04f, 0, .065f});
  b(-4.2f, 2.58f, kZ0 + .02f, .76f, .40f, .05f, kIron, kSatin, .012f);  // clock

  // Entrance: frame, open door, doormat
  for (float x : {-4.72f, -3.08f}) b(x, 1.16f, kZ1 + .08f, .07f, 2.34f, .28f, kTrim);
  b(-3.9f, 2.33f, kZ1 + .08f, 1.7f, .07f, .28f, kTrim);
  b(-4.78f, 1.1f, kZ1 + .9f, .05f, 2.2f, 1.36f, {.34f, .42f, .38f}, kPaint);
  for (float y : {.62f, 1.6f}) b(-4.75f, y, kZ1 + .9f, .03f, .78f, .96f, {.31f, .39f, .35f});
  m.tube({-4.73f, 1.05f, kZ1 + 1.48f}, {-4.67f, 1.05f, kZ1 + 1.48f}, .012f, .012f, kSteel, kSatin), m.ball({-4.65f, 1.05f, kZ1 + 1.48f}, {.03f, .03f, .03f}, {.85f, .72f, .45f}, kSatin);
  b(-3.9f, .008f, 3.55f, 1.4f, .02f, .8f, {.30f, .25f, .18f}, kRug), b(-3.9f, .012f, 3.55f, 1.28f, .02f, .68f, {.69f, .52f, .33f}, kRug);
}

}  // namespace

V3 leafAt(float slid) { return {-3.68f - .99f * slid, 1.145f, kPatio.z + .033f}; }
Solid leafSolid(float slid) {
  V3 c = leafAt(slid);
  return {c.x - kLeafW / 2, kZ0 - .2f, c.x + kLeafW / 2, kZ0 - .04f};
}
void patioLeaf(Mesh& m, V3 c) {  // slim iron round a sheet of glass, which Scene::Glass draws
  constexpr float s = .065f, d = .05f;
  for (float x : {-1.f, 1.f}) m.box(c + V3{x * (kLeafW - s) / 2, 0, 0}, {s, kLeafH, d}, kIron, kSatin, .006f);
  m.box(c + V3{0, (kLeafH - s) / 2, 0}, {kLeafW - s, s, d}, kIron, kSatin, .006f), m.box(c - V3{0, (kLeafH - .12f) / 2, 0}, {kLeafW - s, .12f, d}, kIron, kSatin, .006f);
  m.box(c - V3{0, .28f, 0}, {kLeafW - s, .03f, .03f}, kIron, kSatin, .004f);
}

namespace {

void outdoors(Mesh& m) {
  Dice d{77};
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kPaint, float r = .004f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  V3 deck{.66f, .52f, .40f};
  b(-4.2f, -.08f, -5.78f, 5.2f, .16f, 3.36f, deck, kPlanks, .01f), b(-3.9f, -.08f, 5.4f, 3.4f, .16f, 2.2f, deck, kPlanks, .01f);
  for (float z : {-4.6f, -7.2f}) for (float x : {-6.7f, -1.7f}) b(x, -.3f, z, .12f, .5f, .12f, kDark, kWood);
  // Eaves, seen from outside and through the skylight
  V3 roof{.24f, .25f, .27f};
  b(0, 3.12f, -4.35f, 14, .24f, .6f, roof), b(0, 3.12f, 4.55f, 14, .24f, .6f, roof), b(-6.85f, 3.12f, .1f, .6f, .24f, 9.4f, roof), b(6.85f, 3.12f, .1f, .6f, .24f, 9.4f, roof);
  // Planters, a bench, stepping stones
  for (auto [x, z] : {std::pair{-6.1f, -6.7f}, std::pair{-2.3f, -6.8f}}) pot(m, x, 0, z, .27f, .46f, {.80f, .79f, .76f});
  fern(m, -6.1f, .40f, -6.7f, .85f, 5), bamboo(m, -2.3f, .40f, -6.8f, 1.9f, 8);
  pot(m, -1.95f, 0, -4.75f, .2f, .34f, {.62f, .40f, .30f}), fern(m, -1.95f, .30f, -4.75f, .6f, 15);
  for (float x : {-5.0f, -3.7f}) b(x, .2f, -7.1f, .07f, .4f, .34f, kDark, kWood);
  b(-4.35f, .42f, -7.1f, 1.6f, .05f, .4f, kOak, kWood);
  for (int k = 0; k < 9; ++k) m.lathe({-4.2f + std::sin(float(k) * .8f) * .5f, -.36f, -8.3f - float(k) * .85f}, {{.34f, 0}, {.36f, .04f}, {.32f, .07f}, {0, .075f}}, {.62f, .61f, .58f}, kPaint, 14);
  // Ground with hills rising at a distance
  auto height = [](float x, float z) {
    float r = std::hypot(x, z), k = smooth(13, 60, r);
    return -.36f + k * (1.2f + 1.5f * std::sin(x * .11f + 1) + 1.3f * std::cos(z * .13f + x * .05f)) + .05f * std::sin(x * 1.1f) * std::cos(z * .9f);
  };
  m.block = false;
  constexpr int N = 72;
  for (int zi = 0; zi < N; ++zi)
    for (int xi = 0; xi < N; ++xi) {
      auto warp = [](int k) { float t = float(k) / N * 2 - 1; return t * std::fabs(t) * 75 + t * 8; };  // finer near the house
      V3 p[4];
      for (int k = 0; k < 4; ++k) { float x = warp(xi + (k & 1)), z = warp(zi + (k >> 1)); p[k] = {x, height(x, z), z}; }
      if (std::fabs(p[0].x) < 6 && std::fabs(p[3].x) < 6 && std::fabs(p[0].z) < 3.5f && std::fabs(p[3].z) < 3.5f) continue;  // under the house
      V3 n[4], g{.42f, .50f, .28f};
      for (int k = 0; k < 4; ++k) n[k] = unit({(height(p[k].x - .4f, p[k].z) - height(p[k].x + .4f, p[k].z)) / .8f, 1, (height(p[k].x, p[k].z - .4f) - height(p[k].x, p[k].z + .4f)) / .8f});
      m.patch({p[0], p[1], p[2]}, {n[0], n[1], n[2]}, {g, g, g}, kGrass), m.patch({p[1], p[3], p[2]}, {n[1], n[3], n[2]}, {g, g, g}, kGrass);
    }
  auto onPath = [](float x, float z) { return z < -7.6f && z > -15.6f && std::fabs(x + 4.2f - std::sin((-8.3f - z) / .85f * .8f) * .5f) < .42f; };
  for (int k = 0; k < 34000; ++k) {  // grass, thickest by the deck
    float far = d(), x = d(-15, 7), z = k % 4 ? -7.45f - far * far * 12 : 6.5f + far * far * 7;
    if (onPath(x, z)) continue;
    float clump = .5f + .5f * std::sin(x * 2.3f + std::sin(z * 1.7f) * 2) * std::cos(z * 2.1f + x);
    float y = height(x, z) - .01f, h = d(.07f, .17f) * (.7f + clump * .9f), a = d(0, 2 * kPi), w = d(.008f, .014f);
    V3 s{std::cos(a) * w, 0, std::sin(a) * w}, t{d(-.07f, .07f), h, d(-.07f, .07f)}, p{x, y, z}, tip{d(.46f, .62f), d(.58f, .70f), d(.28f, .36f)}, root{.30f, .38f, .20f}, up = unit({t.x * 2, 1, t.z * 2});
    m.patch({p - s, p + s, p + t}, {up, up, up}, {root, root, tip}, kGrass);
  }
  for (int k = 0; k < 420; ++k) {  // wild flowers, in drifts
    static const V3 hue[] = {{.96f, .94f, .88f}, {.96f, .80f, .30f}, {.66f, .48f, .82f}, {.90f, .42f, .36f}};
    int drift = k % 14;
    Dice at{uint32_t(drift * 977 + 5)};
    float far = at(), cx = at(-12, 4), cz = drift % 4 ? -8.2f - far * 5 : 7.2f + far * 3, x = cx + d(-.9f, .9f), z = cz + d(-.7f, .7f);
    if (onPath(x, z)) continue;
    float y = height(x, z), h = d(.14f, .30f);
    V3 top{x + d(-.04f, .04f), y + h, z + d(-.04f, .04f)};
    m.tube({x, y, z}, top, .003f, .002f, {.36f, .50f, .24f}, kGrass, 3);
    for (int q = 0; q < 5; ++q) m.leaf(top, float(q) * 1.257f + h * 20, .5f, d(.022f, .032f), .011f, .5f, hue[drift % 4], kPaint);
    m.ball(top + V3{0, .004f, 0}, {.007f, .005f, .007f}, drift % 4 == 1 ? V3{.52f, .34f, .16f} : V3{.95f, .80f, .35f}, kPaint, 6);
  }
  for (int k = 0; k < 22; ++k) {  // stones, half in the ground
    float x = d(-13, 5), z = k % 4 ? d(-15, -8) : d(7, 11), s = d(.08f, .30f);
    if (onPath(x, z)) continue;
    m.at({x, height(x, z), z}, d(0, 3)), m.ball({}, {s, s * .55f, s * .75f}, V3{.58f, .57f, .54f} * d(.85f, 1.1f), kPaint, 12);
  }
  m.at({});
  // Lights on a string over the deck, from the eaves to two posts
  V3 ends[] = {{-6.6f, 2.95f, -4.5f}, {-6.65f, 2.45f, -7.3f}, {-1.75f, 2.45f, -7.3f}, {-1.8f, 2.95f, -4.5f}};
  for (int s = 1; s < 3; ++s) m.tube({ends[s].x, -.1f, ends[s].z}, {ends[s].x, 2.5f, ends[s].z}, .04f, .035f, kDark, kWood, 10);
  for (int s = 0; s < 3; ++s) {
    int n = s == 1 ? 15 : 9;
    auto hang = [&](float t) { return mix(ends[s], ends[s + 1], t) - V3{0, (s == 1 ? .42f : .24f) * 4 * t * (1 - t), 0}; };
    for (int k = 0; k < n * 2; ++k) m.tube(hang(float(k) / float(n * 2)), hang(float(k + 1) / float(n * 2)), .006f, .006f, kBlack, kPaint, 4);
    for (int k = 0; k < n; ++k) { V3 p = hang((float(k) + .5f) / float(n)); m.tube(p, p - V3{0, .05f, 0}, .012f, .012f, kBlack, kPaint, 6), m.ball(p - V3{0, .075f, 0}, {.026f, .032f, .026f}, {1, .80f, .50f}, kGlow, 10); }
  }
  for (int k = 0; k < 90; ++k) {  // pines
    float a = d(0, 2 * kPi), r = k < 26 ? d(15, 24) : d(24, 62), x = std::cos(a) * r, z = std::sin(a) * r - 2, h = d(4, 9) * (k < 26 ? .8f : 1), y = height(x, z);
    if (z < 0 && std::fabs(x + 4.2f) < 3.2f && r < 30) continue;  // leave a view from the patio doors
    float w = h * d(.17f, .23f);
    V3 c{d(.22f, .30f), d(.36f, .46f), d(.22f, .28f)};
    m.tube({x, y - .2f, z}, {x, y + h * .5f, z}, h * .02f, h * .012f, {.34f, .25f, .18f}, kPaint, 6);
    int tiers = k < 26 ? 9 : 6;
    for (int s = 0; s < tiers; ++s) {  // ragged skirts of branches
      float t = float(s) / float(tiers), ry = y + h * (.12f + t * .76f), rr = w * (1 - t * .85f), up = h * 1.1f / float(tiers);
      int n = k < 26 ? 18 : 9;
      float turn = d(0, 6);
      for (int q = 0; q < n; ++q) {
        float a0 = (float(q) / float(n)) * 2 * kPi + turn, a1 = a0 + 2 * kPi / float(n), am = (a0 + a1) / 2, r0 = rr * d(.78f, 1.12f);
        V3 top{x, ry + up * 1.15f, z}, l{x + std::cos(a0) * r0 * .72f, ry + up * .16f, z + std::sin(a0) * r0 * .72f}, e{x + std::cos(a1) * r0 * .72f, ry + up * .16f, z + std::sin(a1) * r0 * .72f}, tip{x + std::cos(am) * r0, ry - up * .18f, z + std::sin(am) * r0};
        V3 nn = unit({std::cos(am), .75f, std::sin(am)}), shade = c * d(.82f, 1.12f);
        m.tri(top, l, e, nn, shade, kLeaf), m.tri(l, tip, e, nn, shade * 1.08f, kLeaf);
      }
    }
  }
  for (int k = 0; k < 26; ++k) {  // shrubs along the garden
    float x = k < 13 ? d(-12, -8) : d(0, 5), z = d(-14, -8), s = d(.35f, .8f);
    V3 c{d(.26f, .36f), d(.42f, .54f), d(.20f, .28f)};
    for (int j = 0; j < 4; ++j) m.ball({x + d(-.4f, .4f) * s, height(x, z) + s * d(.3f, .6f), z + d(-.4f, .4f) * s}, V3{s, s * .85f, s} * d(.5f, .75f), c, kLeaf, 10);
  }
  m.block = true;
}

void tvWall(Mesh& m) {
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kPaint, float r = .005f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  b(0, kCeil / 2, kZ0 + .03f, 5.2f, kCeil, .06f, {.72f, .54f, .39f}, kPlanks, 0);
  for (float x : {-2.65f, 2.65f}) b(x, kCeil / 2, kZ0 + .09f, .2f, kCeil, .2f, kDark, kWood, .012f);
  // TV and its light strip
  b(kTv.x, kTv.y, kTv.z, kTvW + .05f, kTvH + .05f, .06f, kBlack, kSatin, .01f);
  b(kTv.x, kTv.y, kTv.z - .07f, 1.6f, .9f, .08f, kBlack);
  b(0, kTv.y + kTvH / 2 - .06f, kTv.z - .045f, 2.5f, .015f, .02f, {.35f, .75f, .62f}, kGlow, 0), b(0, kTv.y - kTvH / 2 + .06f, kTv.z - .045f, 2.5f, .015f, .02f, {.35f, .75f, .62f}, kGlow, 0);
  // Bench with drawers and an open middle
  float z = kZ0 + .3f;
  b(0, .49f, z, 3.3f, .05f, .46f, kOak, kWood, .01f), b(0, .07f, z, 3.24f, .04f, .44f, kOak, kWood);
  for (float x : {-1.6f, -.56f, .56f, 1.6f}) b(x, .28f, z, .04f, .40f, .44f, kOak, kWood);
  b(0, .28f, z - .2f, 3.2f, .40f, .02f, kDark, kWood), b(0, .28f, z, 1.1f, .025f, .4f, kOak, kWood);
  for (float x : {-1.08f, 1.08f}) {
    b(x, .28f, z + .2f, .98f, .36f, .025f, kOak * 1.05f, kWood), b(x, .40f, z + .22f, .22f, .014f, .018f, kIron, kSatin);
  }
  for (float x : {-1.5f, 1.5f}) for (float q : {-.16f, .16f}) m.tube({x, .05f, z + q}, {x, 0, z + q}, .022f, .015f, kIron, kSatin);
  b(-.1f, .135f, z + .02f, .62f, .07f, .30f, kBlack, kSatin), b(.1f, .33f, z + .02f, .5f, .05f, .28f, kBlack, kSatin);
  b(-.34f, .135f, z + .172f, .012f, .012f, .004f, kGreen, kGlow, 0), b(.28f, .33f, z + .162f, .012f, .012f, .004f, {.4f, .7f, 1}, kGlow, 0);
  b(0, .56f, kZ0 + .32f, 1.3f, .075f, .11f, kBlack, kFabric, .02f);  // soundbar
  // Speakers
  for (float x : {-1.95f, 1.95f}) {
    b(x, .56f, kZ0 + .3f, .25f, 1.0f, .30f, {.16f, .13f, .11f}, kWood, .012f), b(x, .03f, kZ0 + .3f, .31f, .05f, .36f, kBlack, kSatin);
    for (auto [y, r] : {std::pair{.86f, .035f}, std::pair{.66f, .08f}, std::pair{.40f, .08f}}) {
      for (int k = 0; k < 2; ++k) m.tube({x, y, kZ0 + .45f}, {x, y, kZ0 + .458f - float(k) * .004f}, k ? r * .82f : r, k ? r * .82f : r * .96f, k ? V3{.07f, .07f, .07f} : kSteel * .55f, kSatin, 28);
      m.ball({x, y, kZ0 + .452f}, {r * .32f, r * .32f, .016f}, kBlack, kSatin);
    }
  }
  // Plants either side, as in the plan
  pot(m, 3.0f, 0, -3.45f, .21f, .40f, {.91f, .90f, .87f}), broadPlant(m, 3.0f, .36f, -3.45f, 1.05f, 3);
  pot(m, 3.45f, .12f, 3.72f, .20f, .34f, {.91f, .90f, .87f}), broadPlant(m, 3.45f, .43f, 3.72f, .95f, 9);
  for (float a = .8f; a < 7; a += kPi / 2) m.tube({3.45f + std::cos(a) * .19f, .32f, 3.72f + std::sin(a) * .19f}, {3.45f + std::cos(a) * .22f, 0, 3.72f + std::sin(a) * .22f}, .014f, .011f, kOak, kWood, 8);
}

void lounge(Mesh& m) {
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kPaint, float r = .006f, float puff = 0) { m.box({x, y, z}, {sx, sy, sz}, c, k, r, puff); };
  b(.1f, -.35f, .02f, 4.1f, .03f, 2.9f, {.80f, .74f, .64f}, kRug, .012f);
  // L-shaped sofa: base, arms, back, then loose cushions
  V3 base = kSofa * .95f;
  b(0, -.16f, 1.37f, 3.84f, .26f, .84f, base, kFabric, .03f), b(-1.55f, -.16f, .35f, .74f, .26f, 1.3f, base, kFabric, .03f);
  b(0, .12f, 1.74f, 3.84f, .70f, .16f, base, kFabric, .05f), b(-1.9f, .12f, .70f, .16f, .70f, 2.0f, base, kFabric, .05f), b(1.86f, .04f, 1.37f, .16f, .46f, .84f, base, kFabric, .05f);
  for (float x : {-1.2f, -.19f, .82f}) b(x + .35f, .04f, 1.28f, 1.0f, .17f, .72f, kSofa, kFabric, .045f, .025f);
  b(-1.47f, .04f, 1.28f, .74f, .17f, .72f, kSofa, kFabric, .045f, .025f), b(-1.47f, .04f, .30f, .74f, .17f, 1.2f, kSofa, kFabric, .045f, .03f);
  for (float x : {-.67f, .31f, 1.29f}) b(x, .33f, 1.60f, .95f, .42f, .17f, kSofa, kFabric, .06f, .035f);
  for (float z : {.22f, 1.05f}) b(-1.76f, .33f, z, .17f, .42f, .82f, kSofa, kFabric, .06f, .035f);
  for (float x : {-1.8f, 1.8f}) for (float z : {1.05f, 1.72f}) m.tube({x, -.28f, z}, {x, -.36f, z}, .022f, .016f, kDark, kWood);
  pillow(m, {-1.50f, .33f, 1.30f}, .65f, {.42f, .53f, .37f}), pillow(m, {-1.08f, .31f, 1.42f}, .18f, {.78f, .50f, .32f});
  pillow(m, {1.16f, .31f, 1.43f}, -.1f, {.42f, .53f, .37f}), pillow(m, {1.52f, .31f, 1.36f}, -.45f, {.55f, .40f, .31f});
  // A throw over the short end
  b(-1.47f, .163f, -.11f, .78f, .022f, .46f, {.87f, .74f, .56f}, kRug, .01f), b(-1.47f, .035f, -.350f, .78f, .27f, .022f, {.87f, .74f, .56f}, kRug, .01f);
  for (int k = 0; k < 20; ++k) m.tube({-1.84f + float(k) * .039f, -.095f, -.350f}, {-1.84f + float(k) * .039f, -.16f, -.355f}, .006f, .004f, {.90f, .80f, .64f}, kFabric, 5);
  // Coffee table with a shelf below
  b(0, .06f, -.1f, 1.84f, .055f, .90f, kOak, kWood, .012f), b(0, -.22f, -.1f, 1.62f, .03f, .70f, kOak * .95f, kWood);
  for (float x : {-.84f, .84f}) for (float z : {-.48f, .28f}) b(x, -.15f, z, .075f, .40f, .075f, kOak * .95f, kWood, .008f);
  for (float z : {-.50f, .30f}) b(0, .01f, z, 1.62f, .06f, .03f, kOak * .95f, kWood);
  V3 mag[4] = {{.75f, .35f, .28f}, {.26f, .42f, .55f}, {.85f, .80f, .70f}, {.32f, .45f, .36f}};
  for (int k = 0; k < 4; ++k) m.at({-.42f, -.196f + float(k) * .02f, -.1f}, .1f * float(k * k % 3) - .1f), b(0, 0, 0, .34f, .018f, .25f, mag[k], kCard, .002f);
  for (int k = 0; k < 2; ++k) m.at({.45f, -.185f + float(k) * .036f, -.08f}, .25f - float(k) * .2f), b(0, 0, 0, .28f, .032f, .21f, mag[3 - k], kCard, .003f);
  m.at({});
  mug(m, -.835f, .088f, -.40f, {.93f, .92f, .89f});
  m.at({.835f, .10f, -.36f}, .12f);  // remote
  b(0, 0, 0, .05f, .02f, .17f, kBlack, kSatin, .008f), b(0, .011f, -.06f, .012f, .004f, .012f, {.9f, .25f, .2f}, kGlow, 0);
  for (int k = 0; k < 6; ++k) b(k % 2 ? .01f : -.01f, .011f, -.03f + float(k / 2) * .025f, .012f, .003f, .012f, {.4f, .4f, .42f}, kPaint, 0);
  m.at({});
}

void stove(Mesh& m) {  // in the corner between the shelf and the patio doors
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kSatin, float r = .008f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  V3 iron{.13f, .13f, .14f};
  m.at(kStove, kPi / 4);
  m.lathe({0, 0, .06f}, {{.60f, 0}, {.60f, .022f}, {.59f, .030f}, {0, .030f}}, {.34f, .34f, .36f}, kGloss, 48);  // slate
  b(0, .07f, 0, .56f, .035f, .42f, iron), b(0, .355f, 0, .56f, .035f, .42f, iron);
  for (float x : {-.265f, .265f}) for (float z : {-.195f, .195f}) b(x, .21f, z, .03f, .30f, .03f, iron);
  Dice d{31};
  for (int row = 0; row < 3; ++row)  // firewood below
    for (int k = 0; k < 5 - row % 2; ++k) {
      V3 c{-.20f + float(k) * .10f + float(row % 2) * .05f, .132f + float(row) * .082f, d(-.015f, .02f)};
      float r = d(.040f, .048f);
      m.tube(c - V3{0, 0, .18f}, c + V3{0, 0, .19f}, r, r, {.40f, .29f, .20f}, kFabric, 9), m.tube(c + V3{0, 0, .1905f}, c + V3{0, 0, .192f}, r * .88f, r * .86f, V3{.86f, .68f, .46f} * d(.85f, 1.05f), kWood, 9);
    }
  b(0, .63f, 0, .56f, .53f, .40f, iron, kSatin, .02f), b(0, .91f, 0, .62f, .035f, .47f, iron, kSatin, .012f);
  // Door: a frame round the glass
  for (float y : {.415f, .83f}) b(0, y, .212f, .48f, .05f, .03f, iron * 1.3f);
  for (float x : {-.215f, .215f}) b(x, .622f, .212f, .05f, .40f, .03f, iron * 1.3f);
  m.tri({-.2f, .43f, .204f}, {.2f, .43f, .204f}, {.2f, .81f, .204f}, {0, 0, 1}, kBlack, kFire), m.tri({-.2f, .43f, .204f}, {.2f, .81f, .204f}, {-.2f, .81f, .204f}, {0, 0, 1}, kBlack, kFire);
  m.tube({-.16f, .462f, .212f}, {.17f, .470f, .210f}, .024f, .021f, {.16f, .10f, .07f}, kFabric, 9), m.tube({-.12f, .500f, .208f}, {.10f, .492f, .212f}, .020f, .022f, {.20f, .11f, .07f}, kFabric, 9);
  m.tube({.265f, .54f, .235f}, {.265f, .70f, .235f}, .010f, .010f, kSteel, kSatin, 10);
  for (float y : {.55f, .69f}) m.tube({.24f, y, .215f}, {.265f, y, .235f}, .006f, .006f, kSteel, kSatin, 6);
  // Pipe, and a kettle keeping warm
  m.tube({0, .92f, -.08f}, {0, kCeil, -.08f}, .075f, .075f, iron, kSatin, 28), m.lathe({0, .925f, -.08f}, {{.10f, 0}, {.10f, .02f}, {.078f, .035f}}, iron, kSatin, 28), m.lathe({0, kCeil - .03f, -.08f}, {{.078f, 0}, {.15f, .01f}, {.15f, .03f}}, iron, kSatin, 28);
  V3 enamel{.72f, .26f, .20f};
  m.lathe({-.17f, .93f, .10f}, {{.075f, 0}, {.088f, .02f}, {.085f, .06f}, {.055f, .10f}, {.03f, .108f}, {.012f, .112f}, {.012f, .125f}, {0, .13f}}, enamel, kGloss, 28);
  m.tube({-.105f, .965f, .13f}, {-.055f, 1.025f, .155f}, .016f, .009f, enamel, kGloss, 10);
  for (int k = 0; k < 8; ++k) { float a = float(k) / 8 * kPi, e = float(k + 1) / 8 * kPi; m.tube({-.17f + std::cos(a) * .075f, 1.0f + std::sin(a) * .085f, .10f}, {-.17f + std::cos(e) * .075f, 1.0f + std::sin(e) * .085f, .10f}, .006f, .006f, kDark, kWood, 6); }
  m.at({});
}

void curtains(Mesh& m) {  // linen, drawn back at the patio doors
  float y = 2.345f, z = kZ0 + .10f;
  m.tube({-5.52f, y, z}, {-2.90f, y, z}, .011f, .011f, kIron, kSatin, 10);
  for (float x : {-5.53f, -2.89f}) m.ball({x, y, z}, {.022f, .022f, .022f}, kIron, kSatin, 12);
  for (float x : {-5.46f, -2.96f}) m.tube({x, y, kZ0}, {x, y, z}, .007f, .007f, kIron, kSatin, 6);
  for (float from : {-5.50f, -3.20f})
    for (int k = 0; k < 8; ++k) {
      float x = from + .02f + float(k) * .037f, in = k % 2 ? .016f : -.014f, sway = .010f * std::sin(float(k) * 2.1f);
      m.tube({x, y - .012f, z + in}, {x + sway, .03f, z + in * 1.5f}, .023f, .029f, {.90f, .86f, .78f}, kFabric, 12);
      if (k % 2) m.tube({x, y - .02f, z}, {x, y + .014f, z}, .016f, .016f, kIron, kSatin, 10);
    }
}

void shelving(Mesh& m) {
  float len = kBayW * kBays, mid = kShelfZ + len / 2, x = kX0 + .18f;
  V3 c{.74f, .56f, .40f};
  m.box({kX0 + .02f, 1.35f, mid}, {.04f, 2.7f, len}, c * .85f, kBoards, 0);
  for (int k = 0; k <= kBays; ++k) m.box({x, 1.35f, kShelfZ + float(k) * kBayW}, {.36f, 2.7f, .045f}, c, kWood);
  for (int k = 0; k <= kRows; ++k) {
    float y = .55f + float(k) * .33f;
    m.box({x, y, mid}, {.34f, .028f, len}, c * 1.05f, kWood, .004f);
    if (k) m.box({kX0 + .30f, y - .019f, mid}, {.012f, .008f, len - .1f}, {1, .74f, .46f}, kGlow, 0);  // light strip under each shelf
  }
  m.box({x + .01f, 2.71f, mid}, {.42f, .06f, len + .1f}, c, kWood, .012f), m.box({x, .035f, mid}, {.32f, .07f, len}, c * .7f, kWood);
  for (int k = 0; k < kBays * 2; ++k) {  // cupboard doors
    float z = kShelfZ + kBayW * (float(k) + .5f) / 2;
    m.box({kX0 + .355f, .305f, z}, {.022f, .45f, kBayW / 2 - .03f}, c * 1.05f, kWood), m.box({kX0 + .365f, .305f, z}, {.014f, .33f, kBayW / 2 - .15f}, c * .95f, kWood);
    m.box({kX0 + .385f, .38f, z + (k % 2 ? -.19f : .19f)}, {.018f, .12f, .014f}, kIron, kSatin);
  }
}

void bazaar(Mesh& m) {
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kPaint, float r = .006f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  V3 w{.68f, .50f, .35f}, card{.78f, .61f, .42f};
  b(4.95f, 1.35f, kZ0 + .02f, 3.0f, 2.7f, .04f, w * .95f, kBoards, 0), b(kX1 - .02f, 1.35f, -2.75f, .04f, 2.7f, 2.5f, w * .95f, kBoards, 0);
  // Counter
  b(4.95f, .48f, -1.75f, 2.8f, .92f, .34f, w, kBoards, 0), b(3.72f, .48f, -2.75f, .34f, .92f, 2.2f, w, kBoards, 0);
  b(4.93f, .06f, -1.75f, 2.88f, .12f, .40f, w * .75f, kWood), b(3.7f, .06f, -2.8f, .40f, .12f, 2.2f, w * .75f, kWood);
  b(4.95f, .98f, -1.74f, 2.96f, .06f, .52f, kOak, kWood, .014f), b(3.72f, .98f, -2.98f, .52f, .06f, 1.96f, kOak, kWood, .014f);
  // Posts, beams and braces
  for (auto [x, z] : {std::pair{3.56f, -1.60f}, std::pair{6.38f, -1.60f}, std::pair{3.56f, kZ0 + .1f}}) b(x, 1.35f, z, .14f, 2.7f, .14f, w, kWood, .014f);
  b(4.97f, 2.58f, -1.60f, 2.96f, .18f, .16f, w, kWood, .014f), b(3.56f, 2.58f, -2.75f, .16f, .18f, 2.4f, w, kWood, .014f);
  m.tube({3.62f, 2.18f, -1.60f}, {3.95f, 2.50f, -1.60f}, .045f, .045f, w, kWood, 4), m.tube({6.32f, 2.18f, -1.60f}, {5.99f, 2.50f, -1.60f}, .045f, .045f, w, kWood, 4), m.tube({3.56f, 2.18f, -1.66f}, {3.56f, 2.50f, -1.99f}, .045f, .045f, w, kWood, 4);
  // Stock on the back shelves
  Dice d{42};
  for (float y : {1.22f, 1.72f, 2.2f}) {
    b(5.0f, y, kZ0 + .2f, 2.8f, .035f, .36f, kOak, kWood);
    for (float x : {3.9f, 5.0f, 6.1f}) b(x, y - .07f, kZ0 + .1f, .03f, .12f, .12f, kIron, kSatin);
    for (float x = 3.82f; x < 6.2f;) {
      float s = d(.16f, .34f), h = d(.14f, .32f);
      if (d() < .55f) {  // a parcel with tape and a label
        m.at({x + s / 2, y + .018f + h / 2, kZ0 + .2f}, d(-.12f, .12f));
        b(0, 0, 0, s, h, .26f, card * d(.9f, 1.08f), kCard, .004f), b(0, h / 2, 0, .035f, .002f, .262f, {.86f, .78f, .62f}, kGloss, 0), b(s * .2f, -h * .12f, .131f, s * .4f, h * .3f, .002f, {.93f, .93f, .90f}, kPaint, 0);
        m.at({});
      } else {  // jars, tins or bottles
        int kind = int(d(0, 3));
        V3 c = kind == 0 ? V3{.72f, .24f, .20f} : kind == 1 ? V3{.30f, .55f, .30f} : V3{.85f, .62f, .25f};
        s = .30f;
        for (int k = 0; k < 6; ++k) {
          V3 p{x + .05f + float(k % 3) * .1f, y + .018f, kZ0 + (k < 3 ? .27f : .14f)};
          if (kind == 2) m.lathe(p, {{.034f, 0}, {.034f, .12f}, {.012f, .16f}, {.012f, .20f}, {0, .20f}}, c, kGloss, 14);
          else m.lathe(p, {{.04f, 0}, {.042f, .01f}, {.042f, .10f}, {.036f, .115f}, {0, .115f}}, c, kGloss, 14), m.lathe(p, {{.0425f, .03f}, {.0425f, .08f}}, {.92f, .90f, .84f}, kPaint, 14);
        }
      }
      x += s + d(.04f, .10f);
    }
  }
  for (int k = 0; k < 3; ++k) m.at({6.18f, .2f + float(k / 2) * .38f, -2.35f - float(k % 2) * .46f}, .05f * float(k)), b(0, 0, 0, .42f, .36f, .40f, card * (.95f + .05f * float(k)), kCard, .005f), b(0, .181f, 0, .05f, .002f, .401f, {.86f, .78f, .62f}, kGloss, 0);
  // On the counter: till, scales, a parcel, a bowl of apples
  m.at({3.74f, 1.01f, -2.45f}, -1.25f);
  b(0, .012f, 0, .20f, .02f, .16f, kBlack, kSatin), b(0, .09f, -.02f, .03f, .16f, .03f, kBlack, kSatin), b(0, .27f, .0f, .44f, .28f, .03f, kBlack, kSatin), b(0, .27f, .017f, .41f, .25f, .002f, {.10f, .42f, .30f}, kGlow, 0);
  for (int k = 0; k < 5; ++k) b(-.07f, .34f - float(k) * .035f, .019f, .20f - float(k * 7 % 4) * .03f, .012f, .002f, {.35f, .95f, .62f}, kGlow, 0);
  m.at({5.95f, 1.15f, -1.76f}, .22f), b(0, 0, 0, .36f, .28f, .28f, card, kCard, .005f), b(0, .141f, 0, .045f, .002f, .282f, {.86f, .78f, .62f}, kGloss, 0), b(.08f, .02f, .141f, .14f, .09f, .002f, {.93f, .93f, .90f}, kPaint, 0);
  m.at({4.35f, 1.03f, -1.72f}, -.3f), b(0, 0, 0, .13f, .035f, .19f, kBlack, kSatin, .01f), b(0, .019f, -.035f, .10f, .003f, .08f, {.25f, .85f, .60f}, kGlow, 0);
  m.at({});
  m.lathe({5.42f, 1.01f, -1.74f}, {{.05f, 0}, {.06f, .01f}, {.13f, .075f}, {.125f, .078f}, {.05f, .02f}, {0, .018f}}, {.45f, .60f, .62f}, kGloss, 28);
  for (int k = 0; k < 6; ++k) m.ball({5.42f + std::cos(float(k) * 1.257f) * (k < 5 ? .06f : 0), 1.08f + (k < 5 ? 0 : .045f), -1.74f + std::sin(float(k) * 1.257f) * (k < 5 ? .06f : 0)}, {.036f, .034f, .036f}, k % 2 ? V3{.78f, .22f, .16f} : V3{.60f, .68f, .24f}, kGloss, 14);
  // Pendant lamp
  V3 l = lamps()[2].pos;
  m.tube({l.x, kCeil, l.z}, {l.x, l.y + .24f, l.z}, .005f, .005f, kBlack, kPaint, 6), m.lathe({l.x, l.y, l.z}, {{.21f, .02f}, {.20f, .05f}, {.08f, .16f}, {.035f, .18f}, {.03f, .26f}, {0, .27f}}, kIron, kSatin, 32), m.ball({l.x, l.y + .06f, l.z}, {.045f, .05f, .045f}, {1, .84f, .6f}, kGlow);
  // Sign board on chains
  b(4.97f, 2.23f, -1.50f, 1.16f, .38f, .04f, {.26f, .17f, .11f}, kWood, .01f);
  for (float x : {4.52f, 5.42f}) m.tube({x, 2.42f, -1.50f}, {x, 2.50f, -1.51f}, .007f, .007f, kIron, kSatin, 6);
  m.at(kKeeper), keeper(m), m.at({});
}

void monitor(Mesh& m, const Screen& at, bool camera) {
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kSatin, float r = .004f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  m.at({at.mid.x, 0, at.mid.z}, at.yaw);
  // The panel, bent around the seat
  constexpr int N = 16;
  const float half = kScreenW / 2 / kScreenBend, y0 = at.mid.y - kScreenH / 2, y1 = at.mid.y + kScreenH / 2, deep = .020f;
  auto on = [&](float a, float y, float back) { return V3{std::sin(a) * (kScreenBend + back), y, kScreenBend - std::cos(a) * (kScreenBend + back)}; };
  auto quad = [&](V3 a, V3 c, V3 d, V3 e, V3 na, V3 nc, V3 col, Material k) {  // a, e on the left with normal na
    Vtx q[4] = {{a, na, toLinear(col), float(k), a.x, a.y}, {c, nc, toLinear(col), float(k), c.x, c.y}, {d, nc, toLinear(col), float(k), d.x, d.y}, {e, na, toLinear(col), float(k), e.x, e.y}};
    for (int t : {0, 1, 2, 0, 2, 3}) m.i.push_back(uint32_t(m.v.size())), m.v.push_back(m.placed(q[t]));
  };
  V3 shell{.115f, .115f, .125f};
  for (int k = 0; k < N; ++k) {
    float a = mix(-half, half, float(k) / N), c = mix(-half, half, float(k + 1) / N);
    V3 na{-std::sin(a), 0, std::cos(a)}, nc{-std::sin(c), 0, std::cos(c)};
    quad(on(a, y0, 0), on(c, y0, 0), on(c, y1, 0), on(a, y1, 0), na, nc, kBlack, kSatin);
    quad(on(a, y0, deep), on(c, y0, deep), on(c, y1, deep), on(a, y1, deep), na * -1, nc * -1, shell, kSatin);
    quad(on(a, y1, 0), on(c, y1, 0), on(c, y1, deep), on(a, y1, deep), {0, 1, 0}, {0, 1, 0}, shell, kSatin), quad(on(a, y0, 0), on(c, y0, 0), on(c, y0, deep), on(a, y0, deep), {0, -1, 0}, {0, -1, 0}, shell, kSatin);
    quad(on(a, y0 + .002f, -.003f), on(c, y0 + .002f, -.003f), on(c, y0 + .016f, -.003f), on(a, y0 + .016f, -.003f), na, nc, {.17f, .17f, .18f}, kSatin);  // strip along the bottom
  }
  for (float s : {-1.f, 1.f}) { V3 n{s * std::cos(half), 0, std::sin(half)}; quad(on(s * half, y0, 0), on(s * half, y0, deep), on(s * half, y1, deep), on(s * half, y1, 0), n, n, shell, kSatin); }
  V3 led = on(half * .93f, y0 + .009f, -.005f);
  b(led.x, led.y, led.z, .010f, .003f, .002f, kGreen, kGlow, 0);
  // Behind: the housing with its vents and a ring of light, then the arm and the foot
  float y = at.mid.y;
  b(0, y - .01f, -.040f, .40f, .30f, .050f, shell, kSatin, .018f);
  for (int k = 0; k < 9; ++k) for (float s : {-1.f, 1.f}) b(s * .135f, y + .085f - float(k) * .018f, -.066f, .085f, .006f, .003f, {.04f, .04f, .045f}, kSatin, 0);
  for (int k = 0; k < 24; ++k) { float a = float(k) * .2618f, c = a + .2618f; m.tube({std::cos(a) * .066f, y - .01f + std::sin(a) * .066f, -.067f}, {std::cos(c) * .066f, y - .01f + std::sin(c) * .066f, -.067f}, .0035f, .0035f, kGreen, kGlow, 6); }
  m.tube({0, y - .01f, -.060f}, {0, y - .01f, -.098f}, .034f, .030f, kIron, kSatin, 20);
  b(0, .955f, -.112f, .052f, .400f, .026f, kIron, kSatin, .008f), b(0, .868f, -.0975f, .020f, .050f, .004f, {.05f, .05f, .05f}, kSatin, .002f);  // with a hole for the cables
  b(0, .771f, -.060f, .26f, .010f, .20f, kIron, kSatin, .004f), b(0, .777f, -.112f, .075f, .012f, .050f, kIron, kSatin, .005f);
  for (float s : {-1.f, 1.f}) m.tube({s * .012f, y - .13f, -.066f}, {s * .012f, .86f, -.130f}, .0035f, .0035f, {.06f, .06f, .065f}, kSatin, 6), m.tube({s * .012f, .86f, -.130f}, {s * .020f, .772f, -.185f}, .0035f, .0035f, {.06f, .06f, .065f}, kSatin, 6);
  if (camera) {
    b(0, y1 + .016f, -.006f, .092f, .028f, .024f, {.09f, .09f, .10f}, kSatin, .010f), b(0, y1 + .001f, -.014f, .050f, .010f, .034f, {.09f, .09f, .10f}, kSatin, .003f);
    m.tube({0, y1 + .016f, .004f}, {0, y1 + .016f, .0085f}, .0085f, .0080f, {.03f, .03f, .05f}, kGloss, 20), b(.026f, y1 + .016f, .0065f, .004f, .004f, .002f, kGreen, kGlow, 0);
  }
  m.at({});
}

void keyboard(Mesh& m, V3 at, float yaw) {  // its back row away from the seat
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kSatin, float r = .002f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  m.at(at, yaw);
  constexpr float U = .0205f;  // one key
  const float x0 = -9.4f * U, z0 = -.0600f;
  b(0, .010f, 0, 19.4f * U, .016f, .152f, {.115f, .115f, .125f}, kSatin, .005f), b(0, .0185f, 0, 18.9f * U, .002f, .142f, {.035f, .20f, .115f}, kGlow, 0);  // light between the keys
  b(0, .006f, .0765f, 19.0f * U, .004f, .002f, kGreen, kGlow, 0);
  V3 dark{.235f, .235f, .255f}, grey{.33f, .33f, .35f}, mint{.20f, .62f, .42f};
  auto key = [&](float x, float z, float w, V3 c) { b(x0 + (x + w / 2) * U, .0235f, z, w * U - .0026f, .0095f, U - .0030f, c, kPaint, .0022f); };
  struct Row { float z; std::initializer_list<float> keys; };
  const Row rows[] = {{0, {1, -1, 1, 1, 1, 1, -.5f, 1, 1, 1, 1, -.5f, 1, 1, 1, 1}}, {1.25f, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2}}, {2.25f, {1.5f, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1.5f}},
                      {3.25f, {1.75f, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2.25f}}, {4.25f, {2.25f, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 2.75f}}, {5.25f, {1.25f, 1.25f, 1.25f, 6.25f, 1.25f, 1.25f, 1.25f, 1.25f}}};
  for (auto& r : rows) {
    float x = 0;
    for (float w : r.keys) {
      if (w > 0) key(x, z0 + r.z * U, w, x == 0 && r.z == 0 ? mint : w > 2 && w < 2.5f && r.z > 3 && r.z < 4 ? mint : w == 1 || w > 6 ? dark : grey);
      x += std::fabs(w);
    }
  }
  for (float r : {0.f, 1.25f, 2.25f}) for (int k = 0; k < 3; ++k) key(15.5f + float(k), z0 + r * U, 1, grey);
  key(16.5f, z0 + 4.25f * U, 1, grey);
  for (int k = 0; k < 3; ++k) key(15.5f + float(k), z0 + 5.25f * U, 1, grey);
  m.at({});
}

void mouse(Mesh& m, V3 at, float yaw) {
  m.at(at, yaw);
  V3 c{.150f, .150f, .165f};
  m.ball({0, .012f, 0}, {.0310f, .0260f, .0560f}, c, kSatin, 24), m.ball({0, .008f, .012f}, {.0335f, .0190f, .0420f}, c * .8f, kSatin, 24);
  m.box({0, .0345f, -.0290f}, {.0016f, .0030f, .0340f}, {.03f, .03f, .035f}, kSatin, 0), m.tube({-.0035f, .0295f, -.0300f}, {.0035f, .0295f, -.0300f}, .0070f, .0070f, {.06f, .06f, .065f}, kSatin, 16), m.tube({-.0012f, .0295f, -.0300f}, {.0012f, .0295f, -.0300f}, .0074f, .0074f, kGreen, kGlow, 16);
  for (float z : {-.004f, .016f}) m.box({-.0318f, .0180f, z}, {.0030f, .0060f, .0150f}, {.30f, .30f, .32f}, kSatin, .0012f);
  m.ball({0, .0372f, .020f}, {.0060f, .0020f, .0060f}, kGreen, kGlow, 12);
  m.at({});
}

// A computer case with a glass side. at: the middle of its foot; its front looks along -z.
void computer(Mesh& m, V3 at) {
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kSatin, float r = .003f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  auto ring = [&](V3 c, float r, float thick, V3 col, Material k, bool flat, int n = 32) {  // flat: lies, else it faces along z
    auto p = [&](int j) { float a = float(j) * 6.2831853f / float(n); return c + (flat ? V3{std::cos(a) * r, 0, std::sin(a) * r} : V3{std::cos(a) * r, std::sin(a) * r, 0}); };
    for (int j = 0; j < n; ++j) m.tube(p(j), p(j + 1), thick, thick, col, k, 6);
  };
  auto cable = [&](std::initializer_list<V3> path, float r, V3 col) {
    const V3* was = nullptr;
    for (const V3& p : path) { if (was) m.tube(*was, p, r, r, col, kFabric, 7); m.ball(p, {r, r, r}, col, kFabric, 8), was = &p; }
  };
  m.at(at);
  const V3 shell{.105f, .105f, .115f}, dark{.050f, .050f, .055f}, metal{.66f, .67f, .70f}, board{.130f, .210f, .185f}, light = kGreen;
  constexpr float W = .125f, H = .52f, D = .265f;  // half the width, the height, half the depth
  // Frame: floor, roof with a vent, the closed side, corner posts, feet
  for (float x : {-.09f, .09f}) for (float z : {-.21f, .21f}) m.tube({x, 0, z}, {x, .022f, z}, .020f, .017f, dark, kSatin, 16);
  b(0, .030f, 0, 2 * W, .018f, 2 * D, shell, kSatin, .006f), b(0, H, 0, 2 * W, .018f, 2 * D, shell, kSatin, .006f), b(-W + .004f, H / 2 + .01f, 0, .008f, H - .02f, 2 * D, shell, kSatin, .002f);
  for (float x : {-W + .009f, W - .009f}) for (float z : {-D + .009f, D - .009f}) b(x, H / 2 + .015f, z, .018f, H - .02f, .018f, shell, kSatin, .004f);
  for (int k = 0; k < 17; ++k) b(0, H + .0095f, -.130f + float(k) * .0210f, .170f, .002f, .010f, dark, kSatin, 0);
  for (int k = 0; k < 4; ++k) b(-.045f + float(k) * .026f, H + .0100f, -.232f, k ? .015f : .012f, .003f, k ? .007f : .012f, k ? dark : V3{.30f, .85f, .55f}, k ? kSatin : kGlow, k ? .001f : 0);  // power button and sockets
  // Fans. The blades turn in the shader: they carry the distance from their axle.
  auto fan = [&](float x, float y, float z, float r, float ahead) {
    b(x, y, z, 2.12f * r, .010f, .024f, dark, kSatin, .002f);
    for (float s : {-1.f, 1.f}) b(x + s * r * 1.03f, y, z, .006f, 2.12f * r, .024f, dark, kSatin, .002f), b(x, y + s * r * 1.03f, z, 2.12f * r, .006f, .024f, dark, kSatin, .002f);
    b(x, y, z + .009f * -ahead, .008f, 2.0f * r, .003f, dark, kSatin, 0);
    ring({x, y, z + ahead * .0125f}, r * .955f, .0040f, light, kGlow, false);
    size_t first = m.v.size();
    for (int k = 0; k < 9; ++k) {
      float a = float(k) * .69813f;
      V3 c{x, y, z}, d{std::cos(a), std::sin(a), 0}, s{-d.y, d.x, 0}, t = unit(s + V3{0, 0, .75f}), n = unit(cross(d, t));
      V3 p0 = c + d * (r * .26f) - t * (r * .12f), p1 = c + d * (r * .26f) + t * (r * .12f), p2 = c + d * (r * .86f) + t * (r * .30f) + s * (r * .10f), p3 = c + d * (r * .90f) - t * (r * .16f) + s * (r * .10f);
      V3 col{.40f, .55f, .50f};
      m.tri(p0, p1, p2, n, col, kSatin), m.tri(p0, p2, p3, n, col, kSatin);
    }
    for (size_t k = first; k < m.v.size(); ++k) m.v[k].mat += .03f, m.v[k].u = m.v[k].p.x - at.x - x, m.v[k].v = m.v[k].p.y - at.y - y;
    m.tube({x, y, z - .010f}, {x, y, z + .010f}, r * .27f, r * .27f, dark, kSatin, 20), m.ball({x, y, z + ahead * .011f}, {r * .10f, r * .10f, .002f}, light, kGlow, 12);
  };
  for (float y : {.125f, .275f, .425f}) fan(0, y, -D + .022f, .070f, -1);  // three at the front
  for (float s : {-1.f, 1.f}) {
    b(s * .0955f, .275f, -D + .016f, .038f, .452f, .006f, shell * 1.25f, kSatin, .001f);
    for (int k = 0; k < 21; ++k) b(s * .0955f, .075f + float(k) * .020f, -D + .0125f, .020f, .007f, .002f, dark, kSatin, 0);
  }
  fan(-.012f, .405f, D - .020f, .055f, -1);                                  // and one at the back
  // Power supply under its cover, with a lit name plate
  b(-.004f, .085f, .030f, .232f, .092f, .455f, {.200f, .200f, .215f}, kSatin, .004f), b(W - .0065f, .085f, .12f, .002f, .040f, .120f, {.12f, .12f, .13f}, kSatin, 0);
  for (int k = 0; k < 3; ++k) b(W - .0052f, .085f, .085f + float(k) * .034f, .0012f, .010f - float(k) * .002f, .020f, light, kGlow, 0);
  for (int k = 0; k < 8; ++k) b(-.004f + .05f, .1318f, -.10f + float(k) * .016f, .10f, .002f, .007f, dark, kSatin, 0);
  // Mainboard: chips, slots, heat sinks, traces
  const float px = -W + .018f;  // its surface
  b(px - .003f, .325f, .030f, .004f, .350f, .330f, board, kSatin, .001f);
  for (int k = 0; k < 11; ++k) b(px, .180f + float(k) * .0075f, .065f + .012f * float(k % 3), .0006f, .0012f, .150f - .010f * float(k % 4), {.42f, .66f, .56f}, kSatin, 0);
  for (int k = 0; k < 7; ++k) b(px + .012f, .480f - .0f, -.005f + float(k) * .015f, .024f, .030f, .009f, metal * .55f, kSatin, .001f), b(px + .012f, .440f - float(k) * .014f, .140f, .026f, .008f, .032f, metal * .55f, kSatin, .001f);
  b(px + .022f, .425f, .158f, .040f, .120f, .030f, {.40f, .40f, .43f}, kSatin, .004f), b(px + .043f, .425f, .158f, .0015f, .090f, .004f, light, kGlow, 0);  // cover over the sockets
  for (int k = 0; k < 4; ++k) {  // memory with a light on each stick
    float z = -.075f + float(k) * .013f;
    b(px + .022f, .400f, z, .040f, .132f, .006f, k % 2 ? V3{.48f, .48f, .52f} : V3{.60f, .60f, .64f}, kSatin, .001f), b(px + .0435f, .400f, z, .004f, .132f, .006f, light * (k % 2 ? .9f : 1.1f), kGlow, 0);
  }
  b(px + .006f, .195f, -.060f, .010f, .050f, .060f, {.46f, .46f, .50f}, kSatin, .003f), b(px + .0115f, .195f, -.060f, .001f, .014f, .030f, light * .8f, kGlow, 0);  // chip set
  b(px + .005f, .205f, .070f, .009f, .022f, .085f, {.50f, .50f, .54f}, kSatin, .002f);                                                                             // drive under a cooler
  for (float y : {.165f, .232f}) b(px + .004f, y, .080f, .009f, .007f, .100f, dark, kSatin, 0);
  b(px + .006f, .330f, -.112f, .012f, .055f, .012f, dark, kSatin, .001f);
  for (int k = 0; k < 6; ++k) m.tube({px, .470f - float(k % 2) * .012f, -.040f + float(k) * .010f}, {px + .010f, .470f - float(k % 2) * .012f, -.040f + float(k) * .010f}, .0035f, .0035f, {.50f, .50f, .52f}, kSatin, 8);
  // Water cooling: pump on the processor, hoses up to the radiator in the roof
  m.tube({px, .385f, .060f}, {px + .048f, .385f, .060f}, .036f, .034f, {.085f, .085f, .095f}, kSatin, 32), m.tube({px + .048f, .385f, .060f}, {px + .0485f, .385f, .060f}, .030f, .030f, {.03f, .05f, .05f}, kGloss, 32);
  for (int k = 0; k < 32; ++k) { float a = float(k) * .19635f, c = a + .19635f; m.tube({px + .049f, .385f + std::cos(a) * .0310f, .060f + std::sin(a) * .0310f}, {px + .049f, .385f + std::cos(c) * .0310f, .060f + std::sin(c) * .0310f}, .0022f, .0022f, light, kGlow, 6); }
  for (int k = 0; k < 3; ++k) b(px + .0495f, .392f - float(k) * .008f, .060f, .001f, .003f, .026f - float(k) * .007f, light, kGlow, 0);
  b(0, .492f, .010f, .170f, .030f, .400f, {.180f, .180f, .195f}, kSatin, .004f);
  for (int k = 0; k < 24; ++k) b(.0855f, .492f, -.170f + float(k) * .0156f, .002f, .022f, .004f, metal * .45f, kSatin, 0);
  for (float z : {-.085f, .100f}) {
    b(0, .470f, z, .160f, .014f, .160f, dark, kSatin, .003f), ring({0, .4625f, z}, .072f, .0035f, light, kGlow, true), m.tube({0, .4625f, z}, {0, .464f, z}, .022f, .022f, {.10f, .10f, .11f}, kSatin, 20);
    for (int k = 0; k < 7; ++k) { float a = float(k) * .8976f; V3 d{std::cos(a), 0, std::sin(a)}, s{-d.z, 0, d.x}; V3 c{0, .4635f, z}; m.tri(c + d * .022f - s * .010f, c + d * .064f - s * .004f, c + d * .060f + s * .026f + V3{0, -.004f, 0}, {0, -1, 0}, {.28f, .38f, .35f}, kSatin), m.tri(c + d * .022f - s * .010f, c + d * .060f + s * .026f + V3{0, -.004f, 0}, c + d * .022f + s * .010f, {0, -1, 0}, {.28f, .38f, .35f}, kSatin); }
  }
  for (float k : {0.f, 1.f}) cable({{px + .040f, .398f - k * .024f, .030f}, {px + .075f, .400f - k * .024f, .012f - k * .012f}, {px + .095f, .420f, -.030f - k * .022f}, {px + .085f, .452f, -.085f - k * .024f}, {px + .080f, .480f, -.120f - k * .024f}}, .0075f, {.200f, .200f, .215f});
  // Graphics card, lying across the board, held by a little post
  const float gy = .262f, gz = .020f;
  b(px + .078f, gy, gz, .140f, .040f, .300f, {.50f, .50f, .54f}, kSatin, .008f), b(px + .076f, gy + .0225f, gz, .132f, .004f, .290f, {.34f, .34f, .37f}, kSatin, .001f);  // body and back plate
  for (int k = 0; k < 6; ++k) b(px + .076f, gy + .0250f, gz - .118f + float(k) * .014f, .085f, .0015f, .006f, dark, kSatin, 0);
  b(px + .1485f, gy + .004f, gz - .060f, .0015f, .005f, .150f, light, kGlow, 0), b(px + .1485f, gy + .004f, gz + .080f, .0015f, .016f, .060f, {.60f, .62f, .64f}, kSatin, 0), b(px + .1495f, gy + .004f, gz + .080f, .0012f, .009f, .046f, light, kGlow, 0);
  for (float z : {-.095f, .0f, .095f}) m.tube({px + .078f, gy - .0205f, gz + z}, {px + .078f, gy - .0225f, gz + z}, .042f, .042f, dark, kSatin, 24), ring({px + .078f, gy - .0225f, gz + z}, .043f, .0022f, light * .8f, kGlow, true, 24);
  b(px + .076f, gy - .0005f, gz + .155f, .130f, .060f, .004f, metal, kSatin, 0), m.tube({.026f, .131f, -.105f}, {.026f, gy - .020f, -.105f}, .0045f, .0045f, metal, kSatin, 10);
  // Cables, in two colours
  for (int k = 0; k < 6; ++k) {
    V3 col = k % 2 ? V3{.22f, .80f, .52f} : V3{.80f, .80f, .80f};
    float z = -.100f + float(k) * .0062f;
    cable({{px + .120f, gy + .012f, z + .010f}, {px + .155f, gy + .036f, z - .006f}, {px + .150f, gy + .020f, z - .050f}, {px + .120f, .190f, z - .062f}, {px + .095f, .132f, z - .060f}}, .0026f, col);
    cable({{px + .010f, .312f + float(k) * .0070f, -.112f}, {px + .026f, .312f + float(k) * .0070f, -.126f}, {px + .020f, .300f + float(k) * .004f, -.150f}, {px - .002f, .290f, -.156f}}, .0026f, col);
  }
  b(0, .285f, D - .004f, 2 * W - .02f, .47f, .004f, shell * 1.6f, kSatin, 0);  // the back wall
  // Frame of the glass and its screws
  for (float z : {-D + .022f, D - .022f}) for (float y : {.052f, H - .022f}) m.tube({W - .001f, y, z}, {W + .006f, y, z}, .0075f, .0065f, metal, kSatin, 16);
  b(W - .020f, .046f, 0, .003f, .004f, .46f, light, kGlow, 0), b(W - .026f, H - .0115f, 0, .012f, .004f, .46f, {.80f, 1, .90f}, kGlow, 0);  // light along the floor and the roof
  // Behind: sockets and leads
  for (int k = 0; k < 5; ++k) b(px + .022f, .455f - float(k) * .022f, D + .001f, .030f, .012f, .006f, k % 2 ? V3{.12f, .30f, .55f} : dark, kSatin, .001f);
  m.at({});
}

void workbench(Mesh& m) {
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kPaint, float r = .006f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  V3 top{.74f, .75f, .77f};
  b(5.97f, .745f, 2.15f, .96f, .04f, 3.9f, top, kSatin, .012f), b(4.72f, .745f, 3.74f, 1.60f, .04f, .82f, top, kSatin, .012f);
  for (auto [x, z] : {std::pair{5.6f, .28f}, std::pair{6.38f, .28f}, std::pair{4.0f, 3.42f}, std::pair{4.0f, 4.08f}, std::pair{5.56f, 3.36f}}) b(x, .36f, z, .05f, .73f, .05f, kIron, kSatin);
  b(6.0f, .36f, .70f, .62f, .62f, .46f, kIron, kSatin, .01f);
  for (int k = 0; k < 3; ++k) b(5.685f, .18f + float(k) * .19f, .70f, .012f, .17f, .42f, {.22f, .22f, .24f}, kSatin), b(5.675f, .22f + float(k) * .19f, .70f, .014f, .012f, .16f, kSteel, kSatin);
  for (int k = 0; k < 3; ++k) monitor(m, screenAt(k), k == 1);
  // One keyboard and one mouse, on a wide mat
  const float mid = screenAt(1).mid.z;
  b(5.72f, .7665f, mid + .06f, .36f, .003f, .92f, {.105f, .105f, .115f}, kFabric, 0);
  for (float s : {-1.f, 1.f}) b(5.72f + s * .179f, .7672f, mid + .06f, .003f, .0026f, .92f, kGreen * .55f, kPaint, 0), b(5.72f, .7672f, mid + .06f + s * .459f, .36f, .0026f, .003f, kGreen * .55f, kPaint, 0);
  keyboard(m, {5.71f, .768f, mid - .03f}, -1.5708f), mouse(m, {5.71f, .768f, mid + .33f}, -1.60f);
  // Headphones on a stand, a notebook with a pen
  V3 hp{5.86f, .765f, mid + .86f};
  m.lathe(hp, {{.055f, 0}, {.055f, .008f}, {.012f, .012f}, {.008f, .02f}, {.008f, .235f}, {0, .24f}}, kIron, kSatin, 24);
  for (int k = 0; k < 12; ++k) { float a = float(k) * .2618f, c = a + .2618f; auto p = [&](float t) { return hp + V3{std::cos(t) * .030f, .165f + std::sin(t) * .092f, std::cos(t) * .078f}; }; m.tube(p(a), p(c), .0085f, .0085f, {.12f, .12f, .13f}, kSatin, 8); }
  for (float s : {-1.f, 1.f}) { V3 c = hp + V3{s * .030f, .135f, s * .078f}, o = unit({s * .030f, 0, s * .078f}); m.tube(c - o * .016f, c + o * .002f, .034f, .037f, {.07f, .07f, .075f}, kFabric, 22), m.tube(c + o * .002f, c + o * .016f, .036f, .028f, {.15f, .15f, .165f}, kSatin, 22), m.tube(c + o * .016f, c + o * .017f, .016f, .016f, kGreen, kGlow, 20); }
  m.at({5.72f, .765f, mid - .74f}, .28f), b(0, .008f, 0, .150f, .014f, .205f, {.20f, .36f, .31f}, kCard, .003f), b(.004f, .008f, 0, .147f, .010f, .200f, {.93f, .92f, .88f}, kPaint, 0), b(.052f, .0155f, 0, .006f, .001f, .206f, {.10f, .12f, .12f}, kFabric, 0);
  m.tube({-.045f, .0195f, -.070f}, {-.020f, .0195f, .062f}, .0042f, .0042f, {.12f, .13f, .15f}, kGloss, 10), m.tube({-.020f, .0195f, .062f}, {-.0175f, .0195f, .075f}, .0042f, .0010f, kSteel, kSatin, 10), m.at({});
  b(6.44f, .80f, 2.1f, .012f, .012f, 3.6f, kGreen, kGlow, 0);  // light strips
  b(5.50f, .722f, 2.1f, .01f, .008f, 3.6f, kGreen * .8f, kGlow, 0);
  b(kX1 - .03f, 2.1f, 2.1f, .05f, .9f, 1.6f, kBlack, kSatin, .01f);
  computer(m, kComputer);
  // Meter, mug, small plant, stool
  m.at({4.82f, .80f, 3.62f}, .35f), b(0, 0, 0, .09f, .035f, .17f, {.16f, .17f, .16f}, kSatin, .012f), b(0, .019f, -.04f, .06f, .003f, .05f, {.45f, .95f, .6f}, kGlow, 0);
  for (int k = 0; k < 6; ++k) b(-.02f + float(k % 3) * .02f, .019f, .01f + float(k / 3) * .025f, .012f, .004f, .012f, k ? V3{.7f, .7f, .7f} : V3{.9f, .3f, .2f}, kPaint, 0);
  m.at({});
  mug(m, 5.30f, .765f, 3.60f, {.24f, .30f, .28f}), succulent(m, 5.05f, .765f, 3.92f, .12f), succulent(m, 5.22f, .765f, 3.98f, .09f);
  m.lathe({5.0f, 0, mid}, {{.20f, .60f}, {.205f, .62f}, {.205f, .655f}, {.19f, .67f}, {0, .675f}}, {.30f, .22f, .16f}, kGloss, 28), m.tube({5.0f, .03f, mid}, {5.0f, .60f, mid}, .022f, .022f, kSteel, kSatin);
  m.lathe({5.0f, 0, mid}, {{.22f, 0}, {.22f, .015f}, {.03f, .04f}, {0, .04f}}, kIron, kSatin, 28);
}

void frontWall(Mesh& m) {  // pictures, coats and a side table between the door and the bench
  auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material k = kPaint, float r = .004f) { m.box({x, y, z}, {sx, sy, sz}, c, k, r); };
  float z = kZ1;
  struct Pic { float x, y, w, h; V3 sky, far, near, sun; };
  for (auto& p : {Pic{.3f, 1.62f, .95f, .68f, {.95f, .80f, .62f}, {.62f, .52f, .56f}, {.28f, .35f, .38f}, {.95f, .52f, .30f}}, Pic{-.68f, 1.72f, .48f, .62f, {.93f, .88f, .78f}, {.80f, .58f, .42f}, {.52f, .33f, .25f}, {.85f, .36f, .24f}}}) {
    b(p.x, p.y, z - .015f, p.w, p.h, .03f, kDark * .8f, kWood, .006f), b(p.x, p.y, z - .031f, p.w - .05f, p.h - .05f, .004f, {.96f, .95f, .92f}, kPaint, 0);
    float w = p.w - .16f, h = p.h - .16f;
    b(p.x, p.y, z - .034f, w, h, .004f, p.sky, kPaint, 0);
    m.tube({p.x + w * .2f, p.y + h * .2f, z - .035f}, {p.x + w * .2f, p.y + h * .2f, z - .038f}, h * .12f, h * .12f, p.sun, kPaint, 24);
    for (int k = 0; k < 10; ++k) {
      float t = (float(k) + .5f) / 10 - .5f, f = h * (.36f + .12f * std::sin(float(k) * 1.1f)), n = h * (.2f + .08f * std::cos(float(k) * .8f + p.x));
      b(p.x + t * w, p.y - h / 2 + f / 2, z - .0385f, w / 10, f, .003f, p.far, kPaint, 0), b(p.x + t * w, p.y - h / 2 + n / 2, z - .041f, w / 10, n, .003f, p.near, kPaint, 0);
    }
  }
  b(-2.3f, 1.72f, z - .012f, 1.0f, .11f, .024f, kOak, kWood, .006f);  // coat rack
  for (int k = 0; k < 4; ++k) { float x = -2.68f + float(k) * .25f; m.tube({x, 1.71f, z - .02f}, {x, 1.72f, z - .09f}, .009f, .009f, kIron, kSatin, 8), m.ball({x, 1.725f, z - .095f}, {.016f, .016f, .016f}, kIron, kSatin, 10); }
  m.lathe({-2.68f, .88f, z - .11f}, {{.17f, 0}, {.155f, .3f}, {.12f, .66f}, {.055f, .80f}, {.03f, .85f}}, {.42f, .47f, .36f}, kFabric, 18), m.lathe({-2.18f, 1.15f, z - .09f}, {{.07f, 0}, {.065f, .3f}, {.05f, .52f}, {.02f, .56f}}, {.75f, .36f, .26f}, kRug, 14);
  for (float x : {.75f, 2.35f}) b(x, .24f, z - .25f, .05f, .48f, .36f, kOak, kWood);  // low cabinet with a record player
  b(1.55f, .50f, z - .25f, 1.72f, .04f, .42f, kOak, kWood, .01f), b(1.55f, .14f, z - .25f, 1.6f, .03f, .36f, kOak, kWood), b(1.55f, .3f, z - .06f, 1.6f, .34f, .02f, kDark, kWood);
  Dice d{9};
  for (int k = 0; k < 44; ++k) b(.82f + float(k) * .033f, .29f, z - .24f, d(.008f, .02f), .28f, .28f, {d(.25f, .85f), d(.25f, .7f), d(.2f, .65f)}, kCard, 0);
  b(1.25f, .565f, z - .25f, .46f, .09f, .36f, {.50f, .33f, .22f}, kWood, .01f), m.lathe({1.21f, .61f, z - .25f}, {{.15f, 0}, {.15f, .012f}, {0, .013f}}, {.07f, .07f, .08f}, kGloss, 40);
  m.lathe({1.42f, .60f, z - .12f}, {{.028f, 0}, {.028f, .02f}, {.016f, .024f}, {.016f, .045f}, {0, .046f}}, kSteel, kSatin, 20);  // the arm turns on this, see arrange()
  for (float x : {1.09f, 1.13f}) m.lathe({x, .61f, z - .10f}, {{.011f, 0}, {.010f, .012f}, {0, .013f}}, kSteel, kSatin, 14);
  for (int row : {0, 5}) {  // ledges for records
    V3 l = recordAt(row + 2) - V3{.025f, kSleeve / 2 + .012f, 0};
    b(l.x, l.y, z - .045f, 1.92f, .022f, .09f, kOak, kWood, .004f), b(l.x, l.y + .016f, z - .084f, 1.92f, .030f, .012f, kOak, kWood, .003f);
  }
  // Lamp with a paper shade
  V3 l = lamps()[4].pos;
  m.lathe({l.x, .52f, l.z}, {{.07f, 0}, {.07f, .02f}, {.035f, .05f}, {.05f, .12f}, {.02f, .22f}, {.012f, .30f}}, {.40f, .50f, .48f}, kGloss, 24), m.lathe({l.x, l.y - .02f, l.z}, {{.17f, 0}, {.11f, .22f}}, {.98f, .80f, .56f}, kGlow, 28);
}

}  // namespace

const std::vector<Solid>& solids() {
  static const Solid still = leafSolid(1);
  static const std::vector<Solid> s = {
      still,                                                                // the patio door's fixed panel
      {-5.15f, -7.3f, -3.55f, -6.9f}, {-2.6f, -7.1f, -2, -6.5f},            // patio bench, planter
      {-4.82f, kZ1 + .2f, -4.7f, kZ1 + 1.6f},                               // front door, standing open
      {kX0, kShelfZ - .1f, kShelfX + .05f, kShelfZ + kBayW * kBays + .1f},  // shelf
      {-1.75f, kZ0, 1.75f, kZ0 + .5f},                                      // TV stand
      {3.5f, kZ0, kX1, -1.55f},                                             // bazaar
      {5.35f, .2f, kX1, kZ1}, {3.9f, 3.35f, kX1, kZ1},                      // workbench
      {-.95f, -.55f, .95f, .35f},                                           // coffee table
      {-1.95f, .95f, 1.95f, 1.75f}, {-1.95f, -.3f, -1.25f, 1.75f},          // sofa
      {.65f, kZ1 - .48f, 2.45f, kZ1},                                       // record cabinet
      {kX0, kZ0, -5.42f, -2.95f},                                           // stove
      {kX0, kZ0 - .1f, -5.3f, kZ0 + .1f}, {-3.1f, kZ0 - .1f, kX1, kZ0 + .1f},  // back wall, patio gap
      {kX0, kZ1 - .1f, -4.7f, kZ1 + .1f}, {-3.1f, kZ1 - .1f, kX1, kZ1 + .1f},  // front wall, door gap
  };
  return s;
}

float floorAt(float x, float z) {
  float in = std::min({x + 2.8f, 2.8f - x, z + 1.9f, 2.1f - z});
  return in < 0 ? 0 : in < .35f ? -.18f : -.36f;
}

Screen screenAt(int i) {
  float a = float(i - 1) * (kScreenW / kScreenBend + .022f);  // along the circle, to the viewer's right
  return {{6.20f - kScreenBend * (1 - std::cos(a)), 1.20f, 1.95f + kScreenBend * std::sin(a)}, {-std::sin(a), 0, std::cos(a)}, -1.5707963f - a};
}

V3 recordAt(int i) { return {2.74f - float(i % 5) * .37f, i < 5 ? 1.75f : 1.34f, kZ1 - .035f}; }

const Lamp* lamps() {
  static const V3 warm{1, .78f, .54f};
  static const Lamp l[kLamps] = {
      {{0, 2.78f, .95f}, {0, -1, -.1f}, warm * 3.4f, 1.05f},            // over the pit
      {{-4.5f, 2.66f, .25f}, {-.80f, -.75f, 0}, warm * 3.2f, 1.12f},    // washes the shelf
      {{4.75f, 2.08f, -2.2f}, {0, -1, 0}, warm * 1.6f, 1.12f},          // bazaar pendant
      {{5.0f, 2.80f, 2.1f}, {.25f, -1, 0}, V3{1, .88f, .72f} * 2.6f, 1.05f},  // workbench
      {{2.12f, .88f, kZ1 - .25f}, {0, -1, -.35f}, warm * .9f, 1.25f},   // lamp on the cabinet
      {{-4.2f, 2.55f, -4.45f}, {0, -1, -.35f}, warm * 3.0f, 1.15f, true},  // patio
      {{-3.7f, 2.78f, 3.25f}, {-.05f, -1, .18f}, warm * 2.2f, 1.02f},   // by the front door
      {kStove + V3{.21f, .62f, .21f}, {.7f, -.12f, .7f}, V3{1, .40f, .11f} * 1.9f, 1.35f},  // the fire
  };
  return l;
}

void buildRoom(Mesh& m) {
  shell(m), outdoors(m), tvWall(m), lounge(m), stove(m), curtains(m), shelving(m), bazaar(m), workbench(m), frontWall(m);
  for (int k : {0, 1, 3, 6}) {  // downlights
    V3 p = lamps()[k].pos;
    if (k == 1) {  // a track spot, turned to the shelf
      m.tube({p.x + .02f, kCeil, p.z}, {p.x + .02f, p.y + .10f, p.z}, .010f, .010f, kIron, kSatin, 8), m.tube({p.x + .09f, p.y + .10f, p.z}, {p.x + .012f, p.y + .015f, p.z}, .045f, .055f, kIron, kSatin, 20);
      m.ball({p.x + .016f, p.y + .02f, p.z}, {.036f, .036f, .036f}, {1, .86f, .64f}, kGlow, 14);
      continue;
    }
    m.lathe({p.x, kCeil - .012f, p.z}, {{.075f, 0}, {.085f, .004f}, {.085f, .014f}}, {.9f, .9f, .9f}, kSatin, 24), m.lathe({p.x, kCeil - .008f, p.z}, {{.07f, 0}, {0, 0}}, {1, .86f, .64f}, kGlow, 24);
  }
  m.box({-4.2f, 2.62f, -4.24f}, {.12f, .16f, .09f}, kBlack, kSatin), m.box({-4.2f, 2.535f, -4.24f}, {.09f, .012f, .07f}, {1, .82f, .55f}, kGlow, 0);
}

void books(Mesh& m, int bay, int row, uint32_t seed) {
  Dice d{seed * 7919u + 13};
  float y = .55f + float(kRows - 1 - row) * .33f + .014f, z = kShelfZ + float(bay) * kBayW + .05f, end = z + kBayW - .1f;
  static const V3 pal[] = {{.48f, .22f, .20f}, {.22f, .30f, .40f}, {.30f, .40f, .30f}, {.72f, .62f, .46f}, {.56f, .40f, .26f}, {.24f, .22f, .26f}, {.80f, .76f, .68f}, {.42f, .30f, .38f}};
  while (z < end - .05f) {
    if (float r = d(); r < .07f) { z += d(.05f, .16f); continue; }
    else if (r < .12f && z < end - .2f) { m.at({kX0 + .2f, y, z + .08f}), succulent(m, 0, 0, 0, .12f), m.at({}), z += .18f; continue; }
    float t = d(.016f, .045f), h = d(.17f, .26f), w = d(.14f, .19f);
    V3 c = pal[int(d(0, 7.99f))] * d(.85f, 1.15f);
    m.box({kX0 + .06f + w / 2 + d(.04f, .07f), y + h / 2, z + t / 2}, {w, h, t}, c, kCard, .002f);
    z += t + .002f;
  }
}

}  // namespace cabin
