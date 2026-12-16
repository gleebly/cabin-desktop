#pragma once
#include <cmath>

namespace cabin {

struct V3 { float x = 0, y = 0, z = 0; };
constexpr V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline V3 unit(V3 a) { float l = std::sqrt(dot(a, a)); return l > 1e-9f ? a * (1 / l) : V3{0, 1, 0}; }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline V3 mix(V3 a, V3 b, float t) { return a + (b - a) * t; }
inline float smooth(float a, float b, float x) { x = std::fmin(1.f, std::fmax(0.f, (x - a) / (b - a))); return x * x * (3 - 2 * x); }

struct Camera {
  V3 pos;
  float yaw = 0, pitch = 0;  // yaw 0 looks along -z, positive turns right
  V3 forward() const { return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)}; }
};

struct Aabb {
  V3 lo, hi;
  bool hit(V3 o, V3 d, float* t) const;  // distance along d to the first hit
};

}  // namespace cabin
