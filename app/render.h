// Minimal GLES 3 renderer for the grey-box room: lit boxes, textured quads, text.
#pragma once
#include <epoxy/gl.h>

#include <cmath>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

typedef struct _cairo cairo_t;

namespace cabin {

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline V3 mix(V3 a, V3 b, float t) { return a + (b - a) * t; }

struct Camera {
  V3 pos;
  float yaw = 0, pitch = 0;  // yaw 0 looks along -z, positive turns right
  V3 forward() const { return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)}; }
};

struct Aabb {
  V3 lo, hi;
  bool hit(V3 o, V3 d, float* t) const;  // distance along d to the first hit
};

enum Material { kFlat = 0, kWood = 1, kGlow = 2 };

class Renderer {
 public:
  bool init(std::string* err);
  void begin(const Camera& c, int w, int h, float fovY, GLuint tvTexture, V3 tvPos);
  void box(V3 center, V3 size, V3 color, Material m = kFlat);
  // right/up are half extents; texture row 0 is the top edge.
  void quad(GLuint tex, V3 center, V3 right, V3 up, float brightness = 1, float alpha = 1);
  void overlay(int w, int h);  // following sprites draw in pixels, no depth
  void sprite(GLuint tex, float x, float y, float w, float h, float alpha = 1);
  void blitFit(GLuint tex, int texW, int texH, int w, int h);  // letterboxed, no 3D

  struct Tex { GLuint id = 0; int w = 0, h = 0; };
  Tex text(const std::string& s, int px, bool pill = false);               // cached
  // iconPath: SVG or PNG, "" draws a disc. Cached.
  void icon(Tex& t, int px, const std::string& path);                 // SVG or PNG file
  void pixels(Tex& t, int w, int h, const std::vector<uint32_t>& argb);  // straight alpha
  Tex caseCover(const std::string& title, V3 color, const std::string& tag, const std::string& iconPath);
  void paint(Tex& t, int w, int h, const std::function<void(cairo_t*)>& f);  // creates or updates

 private:
  GLuint boxProg_ = 0, quadProg_ = 0, vao_ = 0;
  GLint bVP_, bCenter_, bSize_, bColor_, bMat_, bTv_, bTvPos_, qVP_, qC_, qR_, qU_, qMul_;
  float vp_[16];
  std::unordered_map<std::string, Tex> cache_;
};

V3 hashColor(const std::string& s);
bool savePng(const std::string& path, int w, int h);  // reads the bound framebuffer

}  // namespace cabin
