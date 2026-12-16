#include "mesh.h"

#include <algorithm>

namespace cabin {

V3 toLinear(V3 c) { return {std::pow(c.x, 2.2f), std::pow(c.y, 2.2f), std::pow(c.z, 2.2f)}; }

uint32_t Mesh::add(V3 p, V3 n, V3 c, Material m, float u, float w) {
  v.push_back({o_ + turn(p), turn(n), c, float(m), u, w});
  return uint32_t(v.size() - 1);
}

void Mesh::box(V3 c, V3 s, V3 color, Material m, float r, float puff) {
  V3 lin = toLinear(color);
  float H[3] = {s.x / 2, s.y / 2, s.z / 2}, C[3] = {c.x, c.y, c.z};
  float least = std::min({H[0], H[1], H[2]});
  r = std::min(r, least * .98f);
  seed_ = seed_ * 1664525u + 1013904223u;
  float off = float(seed_ >> 16) * .01f;  // so no two pieces share their grain

  // Grid lines across a face: the rounded borders, and more inside when it bulges.
  auto lines = [&](float h) {
    std::vector<float> g;
    int n = r < .001f ? 0 : r < .02f ? 1 : 3;
    for (int k = 0; k < n; ++k) g.push_back(-h + r - r * std::tan(float(n - k) / float(n) * .785398f));
    int inner = puff ? 8 : 1;
    for (int k = 0; k <= inner; ++k) g.push_back((-h + r) + (2 * h - 2 * r) * float(k) / float(inner));
    for (int k = n; k-- > 0;) g.push_back(-g[size_t(k)]);
    return g;
  };
  for (int a = 0; a < 3; ++a)
    for (int side = -1; side <= 1; side += 2) {
      int b = (a + 1) % 3, d = (a + 2) % 3;
      auto gb = lines(H[b]), gd = lines(H[d]);
      uint32_t first = uint32_t(v.size());
      for (float x : gb)
        for (float y : gd) {
          float p[3], q[3], n[3];
          p[a] = float(side) * H[a], p[b] = x, p[d] = y;
          for (int k = 0; k < 3; ++k) q[k] = std::clamp(p[k], -H[k] + r, H[k] - r), n[k] = p[k] - q[k];
          V3 nn = r < .001f ? V3{} : unit({n[0], n[1], n[2]});
          float N[3] = {nn.x, nn.y, nn.z};
          if (r < .001f) N[0] = N[1] = N[2] = 0, N[a] = float(side);
          for (int k = 0; k < 3; ++k) p[k] = q[k] + r * N[k];
          if (r < .001f) p[a] = float(side) * H[a];
          if (puff) {
            float u = x / H[b], w = y / H[d];
            p[a] += float(side) * puff * (1 - u * u) * (1 - w * w);
            float t[3] = {N[0], N[1], N[2]};
            t[b] += puff * 2 * u / H[b] * (1 - w * w), t[d] += puff * 2 * w / H[d] * (1 - u * u);
            V3 k = unit({t[0], t[1], t[2]});
            N[0] = k.x, N[1] = k.y, N[2] = k.z;
          }
          V3 P{p[0] + C[0], p[1] + C[1], p[2] + C[2]};
          float u, w;
          if (m == kPlanks) {  // laid in the world, so neighbouring slabs line up
            V3 W = o_ + turn(P);
            u = a == 1 ? W.z : W.y, w = a == 0 ? W.z : W.x;
          } else if (m == kBoards) {
            V3 W = o_ + turn(P);
            u = a == 0 ? W.z : W.x, w = a == 1 ? W.z : W.y;
          } else {
            bool along = H[b] > H[d];
            u = (along ? p[d] : p[b]) + off, w = (along ? p[b] : p[d]) + off * 3;
          }
          add(P, {N[0], N[1], N[2]}, lin, m, u, w);
        }
      uint32_t nd = uint32_t(gd.size());
      for (uint32_t x = 0; x + 1 < gb.size(); ++x)
        for (uint32_t y = 0; y + 1 < nd; ++y) {
          uint32_t k = first + x * nd + y;
          for (uint32_t t : {k, k + nd, k + 1, k + 1, k + nd, k + nd + 1}) i.push_back(t);
        }
    }
  V3 as = s;
  float q = std::fabs(std::remainder(yaw_, 3.14159265f));
  if (std::fabs(q - 1.5707963f) < .02f) as = {s.z, s.y, s.x};
  else if (q > .02f) return;
  int big = (s.x > .12f) + (s.y > .12f) + (s.z > .12f);
  if (block && (big >= 2 || m == kGlow)) blockers.push_back({o_ + turn(c), as, lin, m == kGlow ? 1.f : 0.f});
}

void Mesh::tri(V3 a, V3 b, V3 c, V3 n, V3 color, Material m) {
  V3 l = toLinear(color);
  for (V3 p : {a, b, c}) i.push_back(add(p, n, l, m, p.x, p.y));
}

void Mesh::patch(const V3 (&p)[3], const V3 (&n)[3], const V3 (&c)[3], Material m) {
  for (int k = 0; k < 3; ++k) i.push_back(add(p[k], n[k], toLinear(c[k]), m, p[k].x, p[k].y));
}

void Mesh::tube(V3 a, V3 b, float ra, float rb, V3 color, Material m, int sides) {
  V3 l = toLinear(color), d = unit(b - a), s = unit(cross(d, std::fabs(d.y) > .9f ? V3{1, 0, 0} : V3{0, 1, 0})), t = cross(s, d);
  float len = std::sqrt(dot(b - a, b - a));
  uint32_t f = uint32_t(v.size());
  for (int k = 0; k <= sides; ++k) {
    float an = float(k) / float(sides) * 6.2831853f;
    V3 n = s * std::cos(an) + t * std::sin(an);
    add(a + n * ra, n, l, m, an * ra, 0);
    add(b + n * rb, n, l, m, an * ra, len);
  }
  for (uint32_t k = 0; k < uint32_t(sides); ++k)
    for (uint32_t x : {0u, 1u, 2u, 2u, 1u, 3u}) i.push_back(f + k * 2 + x);
  for (int e = 0; e < 2; ++e) {  // ends
    V3 o = e ? b : a, n = e ? d : d * -1;
    float r = e ? rb : ra;
    if (r < .002f) continue;
    uint32_t c = add(o, n, l, m, 0, 0);
    for (int k = 0; k <= sides; ++k) {
      float an = float(k) / float(sides) * 6.2831853f;
      add(o + (s * std::cos(an) + t * std::sin(an)) * r, n, l, m, std::cos(an) * r, std::sin(an) * r);
    }
    for (uint32_t k = 1; k <= uint32_t(sides); ++k) for (uint32_t x : {c, c + k, c + k + 1}) i.push_back(x);
  }
}

void Mesh::lathe(V3 base, const std::vector<Ring>& pr, V3 color, Material m, int sides, bool soft) {
  V3 l = toLinear(color);
  size_t n = pr.size();
  auto slope = [&](size_t a, size_t b) {  // outward normal of one profile piece, as (radial, up)
    float dr = pr[b].r - pr[a].r, dy = pr[b].y - pr[a].y, k = std::hypot(dr, dy);
    return k > 1e-6f ? V3{dy / k, -dr / k, 0} : V3{1, 0, 0};
  };
  for (size_t s = 0; s + 1 < n; ++s) {
    V3 here = slope(s, s + 1), n0 = here, n1 = here;
    if (soft && s > 0) if (V3 p = slope(s - 1, s); dot(p, here) > .5f) n0 = unit(p + here);
    if (soft && s + 2 < n) if (V3 p = slope(s + 1, s + 2); dot(p, here) > .5f) n1 = unit(p + here);
    uint32_t f = uint32_t(v.size());
    for (int k = 0; k <= sides; ++k) {
      float an = float(k) / float(sides) * 6.2831853f, c = std::cos(an), z = std::sin(an);
      add(base + V3{c * pr[s].r, pr[s].y, z * pr[s].r}, {c * n0.x, n0.y, z * n0.x}, l, m, an * .1f, pr[s].y);
      add(base + V3{c * pr[s + 1].r, pr[s + 1].y, z * pr[s + 1].r}, {c * n1.x, n1.y, z * n1.x}, l, m, an * .1f, pr[s + 1].y);
    }
    for (uint32_t k = 0; k < uint32_t(sides); ++k)
      for (uint32_t x : {0u, 1u, 2u, 2u, 1u, 3u}) i.push_back(f + k * 2 + x);
  }
}

void Mesh::ball(V3 c, V3 r, V3 color, Material m, int sides) {
  V3 l = toLinear(color);
  uint32_t f = uint32_t(v.size()), rows = uint32_t(sides) / 2, cols = uint32_t(sides) + 1;
  for (uint32_t y = 0; y <= rows; ++y)
    for (uint32_t x = 0; x < cols; ++x) {
      float t = float(y) / float(rows) * 3.14159265f, p = float(x) / float(sides) * 6.2831853f;
      V3 n{std::sin(t) * std::cos(p), std::cos(t), std::sin(t) * std::sin(p)};
      add(c + V3{n.x * r.x, n.y * r.y, n.z * r.z}, unit({n.x / r.x, n.y / r.y, n.z / r.z}), l, m, p * r.x, t * r.y);
    }
  for (uint32_t y = 0; y < rows; ++y)
    for (uint32_t x = 0; x + 1 < cols; ++x) {
      uint32_t k = f + y * cols + x;
      for (uint32_t t : {k, k + 1, k + cols, k + cols, k + 1, k + cols + 1}) i.push_back(t);
    }
}

// An arching leaf with a fold along its middle.
void Mesh::leaf(V3 base, float dir, float rise, float len, float width, float droop, V3 color, Material m) {
  V3 l = toLinear(color), fwd{std::cos(dir), 0, std::sin(dir)}, side{-fwd.z, 0, fwd.x};
  constexpr int N = 7;
  uint32_t f = uint32_t(v.size());
  V3 p = base;
  float a = rise;
  for (int k = 0; k <= N; ++k) {
    float t = float(k) / N, w = width * std::sin(std::pow(t, .7f) * 3.0f + .06f);
    V3 d = fwd * std::cos(a) + V3{0, std::sin(a), 0}, up = unit(cross(side, d));
    if (up.y < 0) up = up * -1;
    for (int s = -1; s <= 1; ++s)
      add(p + side * (float(s) * w) + up * (s ? w * .35f : 0), unit(up - side * (float(s) * .45f)), l * (s ? 1 : 1.25f), m, float(s) * w, t * len);
    p = p + d * (len / N);
    a -= droop / N;
  }
  for (uint32_t k = 0; k < N; ++k)
    for (uint32_t s = 0; s < 2; ++s) {
      uint32_t q = f + k * 3 + s;
      for (uint32_t t : {q, q + 1, q + 3, q + 3, q + 1, q + 4}) i.push_back(t);
    }
}

}  // namespace cabin
