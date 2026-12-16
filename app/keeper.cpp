#include "keeper.h"

#include <algorithm>

namespace cabin {
namespace {

constexpr float kBoard = .070f;  // height of the board under the feet
constexpr V3 kSkinTone{.890f, .655f, .520f}, kHairTone{.265f, .200f, .155f}, kCapTone{.430f, .330f, .250f}, kShirtTone{.800f, .755f, .660f}, kApronTone{.265f, .390f, .300f};
constexpr V3 kLeatherTone{.400f, .270f, .195f}, kTrousers{.165f, .160f, .160f}, kBootTone{.360f, .240f, .175f}, kGrey{.500f, .510f, .530f}, kDark{.100f, .085f, .080f}, kMint{.200f, .720f, .560f};

float len(V3 a) { return std::sqrt(dot(a, a)); }
float hash(V3 p) {
  uint32_t h = uint32_t(int(std::floor(p.x * 5000))) * 374761393u + uint32_t(int(std::floor(p.y * 5000))) * 668265263u + uint32_t(int(std::floor(p.z * 5000))) * 2147483647u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return float((h ^ (h >> 16)) & 0xffffff) / 16777216.f;
}
using Line = std::vector<V3>;

// Facets that look away from a point inside the part they belong to.
struct Facets {
  Mesh& m;
  V3 in{};             // the point inside
  float head = 0;      // 1: follows when the head turns
  float arm = 0;       // 1 and 2: upper and lower arm, below zero on the right; they move at the joints
  float vary = .07f;   // how far the shades differ
  Material mat = kFacet;

  void tri(V3 a, V3 b, V3 c, V3 col) {
    V3 n = cross(b - a, c - a), mid = (a + b + c) * (1.f / 3);
    if (len(n) < 1e-9f) return;
    if (dot(n, mid - in) < 0) std::swap(b, c), n = n * -1;
    n = unit(n);
    col = toLinear(col * (1 + (hash(mid) * 2 - 1) * vary));
    for (V3 p : {a, b, c}) m.i.push_back(uint32_t(m.v.size())), m.v.push_back(m.placed({p + V3{0, kBoard, 0}, n, col, float(mat) + .1f + .8f * head, 0, arm}));
  }
  void quad(V3 a, V3 b, V3 c, V3 d, V3 col) { tri(a, b, c, col), tri(a, c, d, col); }
  void fan(const Line& p, V3 col) { for (size_t k = 1; k + 1 < p.size(); ++k) tri(p[0], p[k], p[k + 1], col); }
  void strip(const Line& a, const Line& b, V3 col, bool closed) {  // between two lines of equal length
    for (size_t k = 0, n = a.size(); k + (closed ? 0 : 1) < n; ++k) {
      size_t j = (k + 1) % n;
      if (k % 2) quad(a[k], a[j], b[j], b[k], col); else quad(b[k], a[k], a[j], b[j], col);
    }
  }
  void loft(const std::vector<Line>& rings, V3 col, bool closed = true) { for (size_t k = 0; k + 1 < rings.size(); ++k) strip(rings[k], rings[k + 1], col, closed); }
  // A flat piece with a thickness: its face, and edges that go back by `deep`.
  void slab(const Line& p, V3 deep, V3 col, bool lined = false) {
    V3 mid{};
    for (V3 a : p) mid = mid + a * (1 / float(p.size()));
    V3 was = in;
    in = mid + deep * (lined ? 8.f : 1.f);
    for (size_t k = 0; k < p.size(); ++k) tri(mid, p[k], p[(k + 1) % p.size()], col);
    in = mid + deep * .5f;
    for (size_t k = 0; k < p.size(); ++k) { V3 a = p[k], b = p[(k + 1) % p.size()]; quad(a, b, b + deep, a + deep, col * .86f); }
    in = was;
  }
  void block(V3 c, V3 x, V3 y, V3 z, V3 col, float narrow = 1) {  // a box from its half axes; narrow: how much of x is left at the top
    V3 was = in;
    in = c;
    Line low{c - x - y - z, c + x - y - z, c + x - y + z, c - x - y + z}, high{c - x * narrow + y - z, c + x * narrow + y - z, c + x * narrow + y + z, c - x * narrow + y + z};
    strip(low, high, col, true), fan(low, col), fan(high, col);
    in = was;
  }
  void block(V3 c, V3 half, V3 col, float narrow = 1) { block(c, {half.x, 0, 0}, {0, half.y, 0}, {0, 0, half.z}, col, narrow); }
  struct Ring { V3 c; float a, b; };  // a: half the width seen from the front, b: from the side
  void limb(const std::vector<Ring>& r, int sides, V3 col, float turn = .5f) {
    V3 was = in;
    std::vector<Line> lines;
    for (size_t k = 0; k < r.size(); ++k) {
      V3 d = unit(r[std::min(k + 1, r.size() - 1)].c - r[k ? k - 1 : 0].c), u = unit(cross(d, {0, 0, 1})), w = cross(u, d);
      Line l;
      for (int j = 0; j < sides; ++j) { float t = 6.2831853f * (float(j) + turn) / float(sides); l.push_back(r[k].c + u * (std::cos(t) * r[k].a) + w * (std::sin(t) * r[k].b)); }
      lines.push_back(l);
    }
    for (size_t k = 0; k + 1 < lines.size(); ++k) in = (r[k].c + r[k + 1].c) * .5f, strip(lines[k], lines[k + 1], col, true);
    in = (r[0].c + r.back().c) * .5f, fan(lines[0], col), fan(lines.back(), col);
    in = was;
  }
  void ribbon(const Line& p, V3 wide, float thick, V3 col, V3 around) {  // a strap laid over `around`
    for (size_t k = 0; k + 1 < p.size(); ++k) {
      V3 a = p[k], b = p[k + 1], ma = unit(around - a) * thick, mb = unit(around - b) * thick;
      in = around, quad(a - wide, a + wide, b + wide, b - wide, col);
      in = (a + b) * .5f, quad(a + wide, b + wide, b + wide + mb, a + wide + ma, col * .8f), quad(a - wide, b - wide, b - wide + mb, a - wide + ma, col * .8f);
    }
  }
};

V3 flip(V3 p, float s) { return {p.x * s, p.y, p.z}; }
Line flip(Line l, float s) { for (V3& p : l) p.x *= s; return l; }
Line both(const Line& half) {  // a ring from its left half, front middle to back middle
  Line l = half;
  for (size_t k = half.size() - 2; k > 0; --k) l.push_back(flip(half[k], -1));
  return l;
}
float along(float t, std::initializer_list<std::pair<float, float>> p) {  // a line through points, in rising order
  auto a = p.begin();
  if (t <= a->first) return a->second;
  for (auto b = a + 1; b != p.end(); a = b++) if (t <= b->first) return mix(a->second, b->second, (t - a->first) / (b->first - a->first));
  return a->second;
}

// ---- head ----------------------------------------------------------------------------------

float faceZ(float x, float y) {
  x = std::fabs(x);
  float mid = along(y, {{1.49f, .140f}, {1.545f, .142f}, {1.605f, .140f}, {1.66f, .150f}}), side = along(y, {{1.49f, .112f}, {1.545f, .122f}, {1.605f, .124f}, {1.66f, .140f}});
  return x < .064f ? mix(mid, side, x / .064f) : mix(side, .055f, (x - .064f) / .048f);
}
struct Spot { float x, y, out; };
void relief(Facets& f, const std::vector<Spot>& p, float s, float bulge, V3 col) {  // a shape on the face; bulge: how far the middle stands out
  Line l;
  V3 mid{};
  for (auto& q : p) l.push_back({q.x * s, q.y, faceZ(q.x, q.y) + q.out}), mid = mid + V3{q.x * s, q.y, 0} * (1 / float(p.size()));
  mid.z = faceZ(mid.x, mid.y) + bulge;
  f.in = mid - V3{0, 0, .05f};
  for (size_t k = 0; k < l.size(); ++k) {
    V3 a = l[k], b = l[(k + 1) % l.size()], back{0, 0, -.022f};
    f.tri(mid, a, b, col), f.quad(a, b, b + back, a + back, col * .88f);
  }
}

void head(Facets& f) {
  f.head = 1;
  // Face
  f.in = {0, 1.58f, 0}, f.vary = .045f;
  f.loft({both({{0, 1.700f, .145f}, {.062f, 1.700f, .135f}, {.106f, 1.700f, .060f}, {.106f, 1.700f, -.040f}, {0, 1.700f, -.110f}}), both({{0, 1.660f, .150f}, {.064f, 1.660f, .140f}, {.110f, 1.660f, .058f}, {.110f, 1.660f, -.040f}, {0, 1.660f, -.115f}}),
          both({{0, 1.605f, .140f}, {.064f, 1.605f, .124f}, {.112f, 1.605f, .055f}, {.112f, 1.605f, -.040f}, {0, 1.605f, -.115f}}), both({{0, 1.545f, .142f}, {.064f, 1.545f, .122f}, {.111f, 1.545f, .055f}, {.108f, 1.545f, -.040f}, {0, 1.545f, -.105f}}),
          both({{0, 1.490f, .140f}, {.060f, 1.490f, .114f}, {.100f, 1.490f, .045f}, {.095f, 1.490f, -.040f}, {0, 1.490f, -.090f}}), both({{0, 1.455f, .110f}, {.045f, 1.455f, .095f}, {.080f, 1.455f, .030f}, {.070f, 1.455f, -.040f}, {0, 1.455f, -.080f}})}, kSkinTone);
  for (float s : {-1.f, 1.f}) {
    // Nose, half of it
    V3 rosy{kSkinTone.x * 1.02f, kSkinTone.y * .92f, kSkinTone.z * .88f}, side{kSkinTone.x * .97f, kSkinTone.y * .88f, kSkinTone.z * .84f};
    V3 t0{0, 1.634f, .151f}, t1{s * .015f, 1.634f, .147f}, p0{0, 1.553f, .185f}, p1{s * .016f, 1.552f, .180f}, b{s * .035f, 1.545f, .134f}, u{0, 1.538f, .146f};
    f.in = {0, 1.58f, .10f}, f.quad(t0, t1, p1, p0, rosy), f.quad(t1, {s * .022f, 1.600f, .134f}, b, p1, side), f.tri(p0, p1, u, side), f.tri(p1, b, u, side);
    // Eye and brow
    f.vary = .02f;
    size_t first = f.m.v.size();
    relief(f, {{.0420f, 1.6145f, .003f}, {.0660f, 1.6145f, .003f}, {.0660f, 1.5900f, .003f}, {.0420f, 1.5900f, .003f}}, s, .004f, {.060f, .046f, .042f});
    for (size_t k = first; k < f.m.v.size(); ++k) f.m.v[k].mat = float(kFacet) + .97f, f.m.v[k].u = f.m.v[k].p.y - kBoard - 1.6000f;  // squeezed when he blinks, see the shader
    f.vary = .10f;
    relief(f, {{.0200f, 1.6490f, .012f}, {.0560f, 1.6520f, .014f}, {.0880f, 1.6440f, .012f}, {.1010f, 1.6210f, .010f}, {.0850f, 1.6260f, .012f}, {.0210f, 1.6300f, .012f}}, s, .017f, kHairTone * .85f);
    // Moustache, lip and beard
    relief(f, {{0, 1.5420f, .018f}, {.0330f, 1.5440f, .018f}, {.0620f, 1.5280f, .020f}, {.0840f, 1.4960f, .018f}, {.0500f, 1.5040f, .020f}, {0, 1.5140f, .024f}}, s, .030f, kHairTone);
    relief(f, {{0, 1.5160f, .004f}, {.0480f, 1.5080f, .004f}, {.0440f, 1.4960f, .004f}, {0, 1.4920f, .006f}}, s, .008f, {.790f, .500f, .410f});
    auto p = [&](float x, float y, float z) { return V3{x * s, y, z}; };
    V3 a0 = p(.1155f, 1.660f, .050f), a1 = p(.1180f, 1.660f, .008f), b0 = p(.1180f, 1.560f, .058f), b1 = p(.1210f, 1.560f, .010f), c0 = p(.0800f, 1.5030f, .126f), c1 = p(.1190f, 1.490f, .016f), d0 = p(.0590f, 1.4880f, .146f), e0 = p(.0330f, 1.4760f, .156f),
       s1 = p(.0200f, 1.4910f, .161f), s0 = p(0, 1.4930f, .163f), g1 = p(.0480f, 1.4500f, .157f), g0 = p(0, 1.4460f, .170f), k = p(.0990f, 1.4580f, .092f), h0 = p(0, 1.4110f, .152f), h1 = p(.0530f, 1.4190f, .132f), h2 = p(.0860f, 1.4330f, .070f), h3 = p(.1000f, 1.4540f, .020f), low = p(0, 1.4500f, .020f);
    f.in = {0, 1.50f, .03f};
    f.quad(a0, a1, b1, b0, kHairTone), f.tri(b0, b1, c1, kHairTone), f.tri(b0, c1, k, kHairTone), f.tri(b0, k, c0, kHairTone), f.tri(c0, k, g1, kHairTone), f.tri(c0, g1, d0, kHairTone), f.tri(d0, g1, e0, kHairTone), f.tri(e0, g1, g0, kHairTone), f.tri(e0, g0, s1, kHairTone), f.tri(s1, g0, s0, kHairTone);
    f.tri(c1, h3, k, kHairTone), f.tri(k, h3, h2, kHairTone), f.tri(k, h2, h1, kHairTone), f.tri(k, h1, g1, kHairTone), f.tri(g1, h1, h0, kHairTone), f.tri(g1, h0, g0, kHairTone);
    f.in = {0, 1.60f, .03f}, f.tri(h0, h1, low, kHairTone * .8f), f.tri(h1, h2, low, kHairTone * .8f), f.tri(h2, h3, low, kHairTone * .8f);
    Line rim{a0, b0, c0, d0, e0, s1, s0};
    for (size_t j = 0; j + 1 < rim.size(); ++j) {  // its edge towards the face
      V3 x = rim[j], y = rim[j + 1], back{0, 0, -.020f}, deep = j < 2 ? p(-.012f, 0, -.004f) : back;
      f.in = (x + y) * .5f + (j < 2 ? V3{0, 0, -.1f} : V3{0, -.1f, 0}), f.quad(x, y, y + deep, x + deep, kHairTone * .8f);
    }
    f.in = p(.115f, 1.55f, .05f), f.quad(a1, b1, b1 + p(-.02f, 0, 0), a1 + p(-.02f, 0, 0), kHairTone * .8f), f.quad(b1, c1, c1 + p(-.03f, 0, 0), b1 + p(-.02f, 0, 0), kHairTone * .8f), f.quad(c1, h3, h3 + p(-.04f, 0, 0), c1 + p(-.03f, 0, 0), kHairTone * .8f);
    // Ear: a rim, and a hollow in it
    f.vary = .06f;
    Line ear{p(.136f, 1.600f, -.043f), p(.140f, 1.618f, -.030f), p(.134f, 1.621f, -.006f), p(.124f, 1.606f, .012f), p(.122f, 1.560f, .012f), p(.126f, 1.540f, -.006f), p(.132f, 1.543f, -.022f), p(.138f, 1.572f, -.041f)}, inner;
    V3 hollow = p(.120f, 1.582f, -.012f);
    for (V3 q : ear) inner.push_back(mix(hollow, q, .66f) + p(.003f, 0, 0));
    f.in = p(.05f, 1.58f, -.012f), f.strip(ear, inner, kSkinTone, true);
    for (size_t j = 0; j < 8; ++j) f.tri(inner[j], inner[(j + 1) % 8], hollow, {.800f, .500f, .400f});
    f.in = hollow;
    Line root;
    for (V3 q : ear) root.push_back(mix(hollow, q, .8f) - p(.030f, 0, 0));
    f.strip(ear, root, kSkinTone * .95f, true);
  }
  // Hair at the back
  f.in = {0, 1.58f, 0}, f.vary = .10f;
  std::vector<Line> back;
  for (Line half : {Line{{.1165f, 1.665f, .030f}, {.121f, 1.665f, -.020f}, {.102f, 1.665f, -.095f}, {.046f, 1.665f, -.132f}, {0, 1.665f, -.137f}}, Line{{.1170f, 1.610f, -.028f}, {.118f, 1.600f, -.060f}, {.100f, 1.600f, -.101f}, {.043f, 1.600f, -.132f}, {0, 1.600f, -.135f}},
                    Line{{.1100f, 1.553f, -.042f}, {.106f, 1.553f, -.070f}, {.083f, 1.553f, -.101f}, {.036f, 1.553f, -.123f}, {0, 1.553f, -.126f}}, Line{{.0820f, 1.505f, -.050f}, {.076f, 1.500f, -.066f}, {.059f, 1.497f, -.080f}, {.029f, 1.497f, -.089f}, {0, 1.497f, -.091f}}}) {
    for (size_t k = 4; k-- > 0;) half.push_back(flip(half[k], -1));
    back.push_back(half);
  }
  f.loft(back, kHairTone, false);
  // Flat cap with a stiff brim
  f.in = {0, 1.70f, 0}, f.vary = .09f;
  Line edge = both({{0, 1.700f, .185f}, {.070f, 1.693f, .170f}, {.122f, 1.664f, .085f}, {.134f, 1.640f, -.020f}, {.095f, 1.626f, -.115f}, {0, 1.620f, -.146f}});
  Line full = both({{0, 1.716f, .200f}, {.080f, 1.708f, .181f}, {.145f, 1.690f, .085f}, {.161f, 1.683f, -.025f}, {.115f, 1.680f, -.128f}, {0, 1.680f, -.163f}});
  Line high = both({{0, 1.754f, .168f}, {.078f, 1.750f, .150f}, {.128f, 1.742f, .070f}, {.139f, 1.742f, -.020f}, {.098f, 1.746f, -.110f}, {0, 1.748f, -.138f}});
  Line top = both({{0, 1.786f, .100f}, {.050f, 1.784f, .085f}, {.078f, 1.786f, .045f}, {.082f, 1.787f, -.010f}, {.055f, 1.787f, -.062f}, {0, 1.787f, -.080f}});
  f.loft({edge, full}, kCapTone * .80f), f.loft({full, high, top}, kCapTone);
  for (size_t k = 0; k < top.size(); ++k) f.tri(top[k], top[(k + 1) % top.size()], {0, 1.800f, .005f}, kCapTone);
  f.in = {0, 2, 0};
  for (size_t k = 0; k < edge.size(); ++k) f.tri(edge[k], edge[(k + 1) % edge.size()], {0, 1.67f, .02f}, kCapTone * .55f);
  Line inner{{-.126f, 1.660f, .078f}, {-.072f, 1.696f, .160f}, {0, 1.704f, .176f}, {.072f, 1.696f, .160f}, {.126f, 1.660f, .078f}}, outer{{-.131f, 1.652f, .120f}, {-.076f, 1.679f, .212f}, {0, 1.688f, .234f}, {.076f, 1.679f, .212f}, {.131f, 1.652f, .120f}};
  auto lower = [](Line l) { for (V3& p : l) p.y -= .012f, p.z -= .004f; return l; };
  f.in = {0, 1.5f, .1f}, f.strip(inner, outer, kCapTone * 1.06f, false);
  f.in = {0, 1.68f, .0f}, f.strip(outer, lower(outer), kCapTone * .85f, false);
  f.in = {0, 1.9f, .1f}, f.strip(lower(inner), lower(outer), kCapTone * .60f, false);
  for (size_t e : {size_t(0), size_t(4)}) f.in = {0, 1.66f, .1f}, f.quad(inner[e], outer[e], lower(outer)[e], lower(inner)[e], kCapTone * .8f);
  f.head = 0;
}

// ---- body ----------------------------------------------------------------------------------

// The apron: half its width, and how far forward it lies in the middle. Bent at 45 % of the width.
float apronHalf(float y) { return along(y, {{.515f, .253f}, {.70f, .232f}, {.86f, .208f}, {.94f, .200f}, {1.05f, .197f}, {1.17f, .160f}, {1.262f, .149f}}); }
float apronZ(float x, float y) {
  float half = apronHalf(y), z = along(y, {{.515f, .192f}, {.70f, .178f}, {.86f, .160f}, {.94f, .158f}, {1.05f, .170f}, {1.17f, .170f}, {1.262f, .160f}}), bend = half * .45f;
  auto at = [&](float q) { return z - 3.0f * q * q; };
  x = std::fabs(x);
  return x < bend ? mix(z, at(bend), x / bend) : mix(at(bend), at(half), (x - bend) / (half - bend));
}
V3 onApron(float x, float y, float out) { return {x, y, apronZ(x, y) + out}; }
void patch(Facets& f, std::vector<Spot> p, float s, float bulge, V3 col, bool lined = true) {  // a pocket, with a dark line around it
  if (lined) {
    std::vector<Spot> rim = p;
    float x = 0, y = 0;
    for (auto& q : p) x += q.x / float(p.size()), y += q.y / float(p.size());
    for (auto& q : rim) q.x += (q.x > x + .01f ? .0035f : q.x < x - .01f ? -.0035f : 0), q.y += q.y > y ? 0 : -.0045f, q.out = std::min(q.out, .0035f);
    patch(f, rim, s, .0035f, col * .50f, false);
  }
  Line l;
  V3 mid{};
  for (auto& q : p) l.push_back(onApron(q.x * s, q.y, q.out)), mid = mid + V3{q.x * s, q.y, 0} * (1 / float(p.size()));
  mid = onApron(mid.x, mid.y, bulge), f.in = mid - V3{0, 0, .1f};
  for (size_t k = 0; k < l.size(); ++k) {
    V3 a = l[k], b = l[(k + 1) % l.size()];
    f.tri(mid, a, b, col), f.quad(a, b, {b.x, b.y, apronZ(b.x, b.y) - .004f}, {a.x, a.y, apronZ(a.x, a.y) - .004f}, col * .78f);
  }
}

void clothes(Facets& f) {
  f.in = {0, 1.2f, 0}, f.vary = .055f;
  f.limb({{{0, 1.360f, -.005f}, .088f, .088f}, {{0, 1.440f, -.008f}, .080f, .082f}, {{0, 1.510f, -.008f}, .076f, .076f}}, 8, kSkinTone * .93f);
  f.loft({both({{0, .880f, .115f}, {.100f, .880f, .095f}, {.172f, .880f, .010f}, {.100f, .880f, -.115f}, {0, .880f, -.125f}}), both({{0, 1.040f, .140f}, {.112f, 1.040f, .108f}, {.185f, 1.040f, .005f}, {.112f, 1.040f, -.125f}, {0, 1.040f, -.137f}}),
          both({{0, 1.200f, .145f}, {.120f, 1.200f, .108f}, {.195f, 1.200f, .000f}, {.122f, 1.200f, -.135f}, {0, 1.200f, -.147f}}), both({{0, 1.330f, .128f}, {.122f, 1.330f, .100f}, {.205f, 1.330f, -.005f}, {.122f, 1.330f, -.125f}, {0, 1.330f, -.137f}}),
          both({{0, 1.410f, .085f}, {.086f, 1.414f, .068f}, {.130f, 1.412f, -.010f}, {.086f, 1.414f, -.085f}, {0, 1.415f, -.096f}}), both({{0, 1.440f, .060f}, {.060f, 1.440f, .045f}, {.080f, 1.440f, -.010f}, {.060f, 1.440f, -.070f}, {0, 1.440f, -.080f}})}, kShirtTone);
  f.in = {0, 1.3f, 0}, f.tri({0, 1.298f, .1440f}, {.052f, 1.400f, .1040f}, {0, 1.425f, .0930f}, kSkinTone * .97f), f.tri({0, 1.298f, .1440f}, {-.052f, 1.400f, .1040f}, {0, 1.425f, .0930f}, kSkinTone * .97f);  // open at the neck
  f.slab({{-.0015f, 1.300f, .1390f}, {.0015f, 1.300f, .1390f}, {.0015f, 1.255f, .1440f}, {-.0015f, 1.255f, .1440f}}, {0, 0, -.01f}, kShirtTone * .6f);
  for (float s : {-1.f, 1.f}) {
    auto p = [&](float x, float y, float z) { return V3{x * s, y, z}; };
    auto set = [&](Line l) { return flip(std::move(l), s); };
    // Collar
    f.vary = .03f;
    V3 cloth = kShirtTone * 1.06f;
    f.slab(set({{.082f, 1.456f, .050f}, {.054f, 1.378f, .118f}, {.108f, 1.338f, .132f}, {.122f, 1.418f, .056f}}), p(-.004f, -.004f, -.010f), cloth, true);
    f.slab(set({{.082f, 1.456f, .050f}, {.122f, 1.418f, .056f}, {.124f, 1.432f, -.030f}, {.092f, 1.468f, -.030f}}), p(-.008f, -.008f, 0), cloth, true);
    f.slab(set({{.092f, 1.468f, -.030f}, {.124f, 1.432f, -.030f}, {.072f, 1.432f, -.112f}, {.054f, 1.474f, -.090f}}), p(-.006f, -.006f, .006f), cloth, true);
    f.slab(set({{.054f, 1.474f, -.090f}, {.072f, 1.432f, -.112f}, {0, 1.430f, -.124f}, {0, 1.476f, -.100f}}), p(0, -.004f, .008f), cloth, true);
    // Sleeve, its turned-up end, arm and hand
    f.vary = .07f;
    auto limb = [&](std::vector<Facets::Ring> r, int sides, V3 col, float turn = .5f) { for (auto& q : r) q.c.x *= s; f.limb(r, sides, col, turn); };
    f.arm = s;
    limb({{{.150f, 1.378f, -.005f}, .040f, .055f}, {{.200f, 1.335f, -.005f}, .074f, .078f}, {{.248f, 1.225f, -.003f}, .072f, .076f}, {{.290f, 1.110f, .000f}, .062f, .068f}}, 8, kShirtTone);
    limb({{{.282f, 1.134f, .000f}, .071f, .076f}, {{.285f, 1.126f, .000f}, .078f, .082f}, {{.309f, 1.058f, .002f}, .079f, .083f}, {{.312f, 1.050f, .002f}, .070f, .074f}}, 8, kShirtTone * 1.03f);
    f.vary = .05f, f.arm = 2 * s;
    limb({{{.297f, 1.100f, .002f}, .034f, .036f}, {{.305f, 1.070f, .002f}, .054f, .057f}, {{.312f, 1.046f, .002f}, .055f, .058f}}, 7, kSkinTone);  // elbow
    limb({{{.305f, 1.070f, .002f}, .052f, .055f}, {{.326f, 1.000f, .004f}, .057f, .058f}, {{.358f, .910f, .012f}, .044f, .047f}, {{.378f, .848f, .018f}, .031f, .037f}}, 7, kSkinTone);
    limb({{{.376f, .852f, .018f}, .031f, .037f}, {{.394f, .800f, .024f}, .029f, .050f}, {{.404f, .742f, .026f}, .021f, .050f}}, 6, kSkinTone, 0);
    for (int k = 0; k < 4; ++k) {
      float z = .064f - float(k) * .0255f, l = k == 0 ? .92f : k == 3 ? .82f : 1.f;
      limb({{{.404f, .752f, z}, .0135f, .0135f}, {{.402f, .752f - .060f * l, z + .001f}, .0130f, .0125f}, {{.376f, .752f - .108f * l, z + .002f}, .0105f, .0105f}}, 5, kSkinTone);
    }
    limb({{{.388f, .815f, .050f}, .018f, .020f}, {{.364f, .765f, .078f}, .0160f, .0160f}, {{.344f, .722f, .080f}, .0115f, .0115f}}, 5, kSkinTone);
    f.arm = 0;
    // Legs and boots
    limb({{{.092f, .930f, -.015f}, .088f, .095f}, {{.102f, .700f, .000f}, .090f, .105f}, {{.108f, .500f, .012f}, .078f, .085f}, {{.110f, .330f, .000f}, .090f, .098f}, {{.110f, .265f, .000f}, .066f, .075f}}, 8, kTrousers);
    limb({{{.110f, .290f, .000f}, .074f, .080f}, {{.110f, .235f, .000f}, .076f, .082f}}, 8, kBootTone * 1.12f);
    limb({{{.110f, .250f, .000f}, .058f, .064f}, {{.112f, .110f, .000f}, .058f, .068f}, {{.112f, .020f, -.005f}, .060f, .072f}}, 8, kBootTone);
    f.block(p(.125f, .052f, .090f), p(.056f, 0, -.010f), {0, .034f, 0}, p(.016f, 0, .085f), kBootTone, .72f), f.block(p(.120f, .010f, .055f), p(.062f, 0, -.012f), {0, .012f, 0}, p(.022f, 0, .128f), kDark);
    for (int k = 0; k < 4; ++k) f.block(p(.113f, .100f + float(k) * .034f, .072f + (k ? 0 : .012f)), {.026f, .005f, .006f}, kBootTone * .6f);
  }

  // Apron. The lowest facets are stained.
  f.vary = .085f;
  auto row = [](float y, float dip, float out) {
    float h = apronHalf(y);
    Line l;
    for (float t : {-1.f, -.45f, 0.f, .45f, 1.f}) { float x = t * h, lower = dip * (1 - t * t); l.push_back({x, y - lower, apronZ(x, y) + out}); }
    return l;
  };
  std::vector<Line> rows{row(1.262f, 0, 0), row(1.170f, 0, 0), row(1.050f, 0, 0), row(.940f, 0, 0), row(.860f, 0, 0), row(.700f, 0, 0), row(.515f, .042f, 0)};
  f.in = {0, .9f, -.3f}, f.loft(rows, kApronTone, false);
  for (size_t k = 0; k + 1 < rows.size(); ++k)
    for (size_t e : {size_t(0), size_t(4)}) f.in = {0, rows[k][e].y, 0}, f.quad(rows[k][e], rows[k + 1][e], rows[k + 1][e] * .955f + V3{0, rows[k + 1][e].y * .045f, 0}, rows[k][e] * .955f + V3{0, rows[k][e].y * .045f, 0}, kApronTone * .7f);
  f.in = {0, .9f, .1f};
  for (size_t k = 0; k < 4; ++k) f.quad(rows[0][k], rows[0][k + 1], rows[0][k + 1] - V3{0, 0, .012f}, rows[0][k] - V3{0, 0, .012f}, kApronTone * 1.15f), f.quad(rows[6][k], rows[6][k + 1], rows[6][k + 1] - V3{0, 0, .012f}, rows[6][k] - V3{0, 0, .012f}, kApronTone * .6f);
  f.in = {0, .6f, -.3f};
  V3 stain = mix(kApronTone, {.36f, .27f, .19f}, .62f);
  for (size_t k = 0; k < 4; ++k) {
    V3 a = rows[6][k], b = rows[6][k + 1], out{0, 0, .0015f};
    f.tri(a + out, mix(a, b, .62f) + out, mix(mix(a, b, .20f), mix(rows[5][k], rows[5][k + 1], .24f), k % 2 ? .42f : .30f) + out, stain);
  }
  // Bib: straps, patches with a rivet, the pocket with the mark of the Bazaar
  for (float s : {-1.f, 1.f}) {
    f.vary = .06f;
    f.ribbon({onApron(s * .122f, 1.250f, .004f), {s * .124f, 1.335f, .124f}, {s * .132f, 1.418f, .072f}, {s * .136f, 1.434f, -.010f}}, {.021f, 0, 0}, .010f, kApronTone * 1.08f, {s * .12f, 1.2f, 0});
    f.slab({onApron(s * .122f - .024f, 1.270f, .018f), onApron(s * .122f + .024f, 1.270f, .018f), onApron(s * .122f + .024f, 1.212f, .018f), onApron(s * .122f - .024f, 1.212f, .018f)}, {0, 0, -.022f}, kLeatherTone * 1.1f);
    f.block(onApron(s * .122f, 1.240f, .021f), {.0100f, .0100f, .0050f}, kGrey * 1.2f);
  }
  f.vary = .05f;
  patch(f, {{-.100f, 1.168f, .009f}, {0, 1.168f, .009f}, {.100f, 1.168f, .009f}, {.100f, 1.040f, .009f}, {0, 1.012f, .009f}, {-.100f, 1.040f, .009f}}, 1, .010f, kApronTone * 1.04f);
  auto mark = [&](float x, float y) { return V3{x, y, apronZ(0, 1.09f) + .0160f - std::fabs(x) * (apronZ(0, 1.09f) - apronZ(.1f, 1.09f)) * 10}; };
  f.in = {0, 1.09f, 0}, f.vary = .02f;
  for (int k = 0; k < 4; ++k) {  // a C of four pieces, and three dots
    auto at = [&](int j, float r) { float a = (60 + float(j) * 60) * .0174533f; return mark(-.014f + std::cos(a) * r, 1.092f + std::sin(a) * r); };
    V3 c = k == 0 ? kMint * 1.10f : k == 1 ? V3{.420f, .850f, .600f} : k == 2 ? kMint : V3{.150f, .620f, .520f};
    f.quad(at(k, .053f), at(k + 1, .053f), at(k + 1, .027f), at(k, .027f), c);
  }
  for (auto [x, y, r] : {std::tuple{.052f, 1.124f, .0070f}, std::tuple{.039f, 1.096f, .0095f}, std::tuple{.063f, 1.071f, .0120f}})
    for (int j = 0; j < 6; ++j) { float a = float(j) * 1.0472f, b = a + 1.0472f; f.tri(mark(x, y), mark(x + std::cos(a) * r, y + std::sin(a) * r), mark(x + std::cos(b) * r, y + std::sin(b) * r), kMint * (j % 2 ? 1.1f : .95f)); }
}

void belt(Facets& f) {
  f.vary = .08f;
  auto round = [](float y) {
    Line l{onApron(0, y, .010f), onApron(apronHalf(y) * .45f, y, .010f), {apronHalf(y) + .010f, y, apronZ(apronHalf(y), y) + .006f}, {.186f, y, -.030f}, {.110f, y, -.136f}, {0, y, -.148f}};
    return both(l);
  };
  f.in = {0, .888f, 0}, f.strip(round(.858f), round(.920f), kLeatherTone, true);
  auto in = [&](float y) { Line l = round(y); for (V3& p : l) p = {p.x * .93f, p.y, p.z * .93f}; return l; };
  f.in = {0, .80f, 0}, f.strip(round(.920f), in(.920f), kLeatherTone * 1.1f, true);
  f.in = {0, 1.0f, 0}, f.strip(round(.858f), in(.858f), kLeatherTone * .6f, true);
  f.vary = .03f, f.block(onApron(0, .889f, .014f), {.044f, .035f, .007f}, kGrey * 1.1f), f.block(onApron(0, .889f, .0215f), {.034f, .025f, .0015f}, kGrey * 1.2f);
  // Pouches: on the hips and behind
  f.vary = .08f;
  auto pouch = [&](V3 c, float yaw, float w, float h, float d) {
    V3 x{std::cos(yaw), 0, -std::sin(yaw)}, z{std::sin(yaw), 0, std::cos(yaw)}, y{0, 1, 0};
    f.block(c, x * w, y * h, z * d, kLeatherTone, .90f);
    V3 a = c + y * (h * 1.03f), o = z * (d + .007f);
    f.slab({a - x * w + o, a + x * w + o, a + x * w + o - y * (h * .62f), a + o - y * (h * .98f), a - x * w + o - y * (h * .62f)}, z * -.009f, kLeatherTone * 1.12f);
    f.block(a + y * .003f, x * (w * 1.03f), y * .006f, z * (d + .007f), kLeatherTone * 1.15f);
    f.block(a + o - y * (h * .74f), x * .0090f, y * .0090f, z * .0040f, kGrey * 1.15f);
  };
  for (float s : {-1.f, 1.f}) pouch({s * .236f, .812f, .030f}, s * 1.15f, .050f, .078f, .032f), pouch({s * .085f, .850f, -.170f}, 3.1416f, .042f, .052f, .026f);
  // Pockets with tools
  for (float s : {-1.f, 1.f}) f.vary = .08f, patch(f, {{.060f, .790f, .034f}, {.135f, .784f, .044f}, {.208f, .788f, .032f}, {.206f, .660f, .020f}, {.136f, .630f, .028f}, {.064f, .664f, .022f}}, s, .050f, kApronTone * 1.03f);
  f.vary = .03f;
  auto at = [](float x, float y) { return onApron(x, y, .022f); };
  // Wrench
  f.slab({at(-.172f, .760f) + V3{0, 0, .010f}, at(-.150f, .760f) + V3{0, 0, .010f}, at(-.153f, .895f) + V3{0, 0, .010f}, at(-.173f, .895f) + V3{0, 0, .010f}}, {0, 0, -.012f}, kGrey);
  for (float s : {-1.f, 1.f}) {
    V3 c = at(-.163f, .895f) + V3{0, 0, .012f};
    auto p = [&](float x, float y) { return c + V3{x * s, y, 0}; };
    f.slab({p(0, -.014f), p(.018f, -.008f), p(.036f, .014f), p(.013f, .018f), p(0, .012f)}, {0, 0, -.016f}, kGrey * 1.05f), f.slab({p(.013f, .018f), p(.036f, .014f), p(.038f, .036f), p(.022f, .058f), p(.014f, .050f)}, {0, 0, -.016f}, kGrey * 1.12f);
  }
  // Screwdrivers
  auto driver = [&](float x, V3 col, float lean, float high) {
    V3 a = at(x, .770f), b = at(x + lean * .25f, .812f + high), c = at(x + lean, .905f + high);
    f.limb({{a, .0130f, .0130f}, {mix(a, b, .8f), .0150f, .0150f}, {b, .0105f, .0105f}}, 6, col), f.limb({{b, .0060f, .0060f}, {mix(b, c, .78f), .0060f, .0060f}, {mix(b, c, .84f), .0105f, .0050f}, {c, .0075f, .0025f}}, 6, kGrey * 1.15f);
  };
  driver(-.104f, {.850f, .600f, .120f}, .016f, 0), driver(.098f, {.720f, .160f, .130f}, -.012f, .014f);
  // Scanner: grip, body with a screen, trigger
  V3 g0 = at(.150f, .760f), g1 = at(.166f, .865f) + V3{0, 0, .006f};
  f.limb({{g0, .0170f, .0190f}, {g1, .0170f, .0190f}}, 6, {.200f, .200f, .210f});
  V3 x = unit({1, .10f, .25f}), z = unit({-.22f, .35f, 1}), y = cross(z, x), c = g1 + V3{.012f, .036f, .012f};
  f.block(c, x * .052f, y * .028f, z * .030f, {.300f, .310f, .330f}), f.block(c + x * .006f + z * .031f, x * .042f, y * .0235f, z * .003f, {.180f, .185f, .195f});
  f.mat = kGlow, f.vary = 0, f.block(c + x * .006f + z * .0345f, x * .031f, y * .0150f, z * .0015f, {.330f, .620f, .200f}), f.mat = kFacet;
  f.vary = .03f, f.block(g1 + V3{.022f, -.012f, .014f}, {.007f, .015f, .008f}, {.740f, .150f, .130f});
}

void harness(Facets& f) {
  f.vary = .08f;
  for (float s : {-1.f, 1.f}) {
    Line loop;
    for (V3 p : {V3{.160f, 1.432f, -.005f}, V3{.164f, 1.398f, .078f}, V3{.176f, 1.300f, .116f}, V3{.190f, 1.190f, .104f}, V3{.202f, 1.085f, .040f}, V3{.200f, 1.085f, -.060f}, V3{.184f, 1.210f, -.130f}, V3{.166f, 1.350f, -.122f}, V3{.160f, 1.432f, -.005f}}) loop.push_back(flip(p, s));
    f.ribbon(loop, {.019f, 0, 0}, .016f, kLeatherTone, {s * .17f, 1.25f, 0});
    f.ribbon({{s * .140f, 1.440f, -.010f}, {s * .125f, 1.350f, -.142f}, {s * .020f, 1.170f, -.162f}, {s * -.150f, .900f, -.130f}}, {.020f, 0, 0}, .012f, kLeatherTone * .96f, {0, 1.2f, 0});  // crossed behind
  }
}

void board(Facets& f) {
  auto ring = [](float r, float y) { Line l; for (int k = 0; k < 12; ++k) { float a = (float(k) + .5f) * .5235988f; l.push_back({std::sin(a) * r, y - kBoard, std::cos(a) * r}); } return l; };
  V3 wood{.420f, .290f, .200f};
  f.in = {0, -.035f, 0}, f.vary = .09f;
  f.loft({ring(.352f, 0), ring(.360f, .006f), ring(.360f, .026f), ring(.348f, .030f)}, wood), f.loft({ring(.348f, .044f), ring(.360f, .048f), ring(.360f, .070f), ring(.350f, .076f)}, wood);
  f.in = {0, -1, 0}, f.strip(ring(.350f, .076f), ring(.318f, .076f), wood * 1.12f, true), f.in = {0, -.035f, 2}, f.fan(ring(.318f, .070f), wood * .95f);
  f.in = {0, -1, 0}, f.fan(ring(.318f, .070f), wood * .95f);
  f.in = {0, -.035f, 0}, f.mat = kGlow, f.vary = 0, f.strip(ring(.348f, .030f), ring(.348f, .044f), {.250f, .800f, .450f}, true), f.mat = kFacet;
}

}  // namespace

void keeper(Mesh& m) {
  Facets f{m};
  board(f);
  size_t first = m.v.size();
  clothes(f), harness(f), belt(f), head(f);
  // Soft shade from what is above: under the cap, the beard, the belt and between the arms
  for (size_t k = first; k < m.v.size(); ++k) {
    float y = m.v[k].p.y - kBoard, shade = 1;
    if (int(m.v[k].mat) != kFacet) continue;
    if (y < 1.43f && y > 1.30f && m.v[k].n.z > 0) shade = .80f + .20f * smooth(1.42f, 1.32f, y);
    if (y < .856f && y > .80f) shade = .82f + .18f * smooth(.856f, .80f, y);
    m.v[k].c = m.v[k].c * shade;
  }
}

float KeeperIdle::any(float lo, float hi) {
  seed_ = seed_ * 1664525u + 1013904223u;
  return lo + (hi - lo) * float(seed_ >> 8) / 16777216.f;
}

void KeeperIdle::start(What w, double t) {
  what_ = last_ = w, since_ = t, leftHand_ = w == Belt && any(0, 1) < .5f;
  length_ = w == Wave ? 2.6f : w == Beard ? 4.2f : w == Cap ? 2.4f : w == Belt ? any(6, 10) : 3.2f;
}

const KeeperPose& KeeperIdle::at(double t, V3 visitor) {
  float dt = std::clamp(float(t - now_), 0.f, .1f), s = float(std::fmod(t, 3600));
  now_ = t;
  V3 d = visitor - kKeeper;
  float away = std::hypot(d.x, d.z);
  bool here = away < 5.2f && d.z > -.5f;
  // Who comes up to the counter gets a wave
  if (away > 4.6f) known_ = false;
  if (!known_ && away < 3.4f && here) known_ = greet_ = true, length_ = std::min(length_, float(t - since_) + .6f);  // what is under way ends first
  if (what_ != Rest && t - since_ > length_) what_ = Rest, next_ = t + any(3.5f, 9);
  if (greet_ && what_ == Rest) greet_ = false, start(Wave, t);
  if (what_ == Rest && t > next_) {
    What w = What(int(any(float(Beard), float(What_) - .001f)));
    start(w == last_ ? (w == Neck ? Beard : What(w + 1)) : w, t);
  }
  float in = float(t - since_), on = what_ == Rest ? 0 : smooth(0, .55f, in) * (1 - smooth(length_ - .6f, length_, in));

  // Head: at the visitor, or around the shop, never in one jump
  if (t > glance_) glance_ = t + any(2.2f, 5.5f), lookYaw_ = any(-.75f, .75f), lookPitch_ = any(-.05f, .22f);
  bool aside = here && what_ == Rest && std::fmod(t, 17) > 15.2;  // a look at the shelves in between
  float yaw = here && !aside ? std::clamp(std::atan2(d.x, d.z), -.95f, .95f) : lookYaw_, pitch = here && !aside ? std::clamp(-std::atan2(visitor.y - 1.68f, std::max(away, .5f)), -.30f, .30f) : lookPitch_;
  float follow = 1 - std::exp(-dt * 5);
  KeeperPose& p = pose_;
  static constexpr float kNod = 2.2f;
  p.yaw += (yaw - p.yaw) * follow;
  p.pitch += (pitch + (what_ == Wave ? .16f * smooth(.5f, .75f, in) * (1 - smooth(.85f, 1.2f, in)) : what_ == Cap ? .12f * on : 0) - p.pitch) * (1 - std::exp(-dt * 9));
  p.roll = .030f * std::sin(s * .53f) + .022f * std::sin(s * .31f + 1) + (what_ == Neck ? .30f * on * std::sin(in * kNod) : what_ == Beard ? .07f * on : what_ == Wave ? -.05f * on : 0);
  if (t > blink_ + .22) blink_ = t + any(1.8f, 5.5f);
  p.shut = std::max(0.f, 1 - std::fabs(float(t - blink_) - .10f) / .10f);

  // Body: weight from one foot to the other
  p.sway = .016f * std::sin(s * .42f) + .006f * std::sin(s * .97f + 2);
  p.twist = .055f * std::sin(s * .29f + .6f) + .16f * p.yaw;
  p.breath = std::sin(s * 1.5f);
  p.lift = what_ == Neck ? .012f * on * (1 - std::cos(in * kNod * 2)) : 0;

  // Arms: they hang and swing a little, until one has something to do
  using Arm = KeeperPose::Arm;
  Arm r{.05f + .035f * std::sin(s * .61f), .07f + .015f * p.breath, .10f, .20f + .05f * std::sin(s * .47f + 1)}, l{.04f + .035f * std::sin(s * .57f + 2), .07f + .015f * p.breath, .10f, .22f + .05f * std::sin(s * .52f)};
  auto blend = [](Arm& a, Arm b, float k) { a = {mix(a.raise, b.raise, k), mix(a.close, b.close, k), mix(a.inward, b.inward, k), mix(a.bend, b.bend, k)}; };
  if (what_ == Wave) { float w = std::sin(in * 9.5f) * smooth(.35f, .7f, in); blend(r, {1.20f, -.45f + .10f * w, .30f + .26f * w, 2.10f}, on); }
  if (what_ == Beard) { float w = std::sin(in * 4.2f); blend(r, {.10f + .05f * w, -.38f, 1.22f, 2.40f - .07f * w}, on); }
  if (what_ == Cap) { float w = smooth(.7f, 1.0f, in) * (1 - smooth(1.1f, 1.5f, in)); blend(r, {.74f + .05f * w, -.79f, 1.12f, 2.20f}, on); }
  if (what_ == Belt) blend(leftHand_ ? l : r, {-.38f, .30f, .44f, 1.55f}, on);
  p.right = r, p.left = l;
  return p;
}

}  // namespace cabin
