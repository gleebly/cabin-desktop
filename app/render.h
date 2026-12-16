// Text, icons and everything drawn flat on the screen. The room is in scene.h.
#pragma once
#include <epoxy/gl.h>

#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "vec.h"

typedef struct _cairo cairo_t;
typedef struct _PangoLayout PangoLayout;

namespace cabin {

struct Tex { GLuint id = 0; int w = 0, h = 0; };

// Textures by name. When it is full, the half goes that was not used for longest, so never
// one that is on the screen right now.
class TexCache {
 public:
  explicit TexCache(size_t most) : most_(most) {}
  Tex* find(const std::string& key);  // null if it is not there
  Tex& add(const std::string& key);   // valid until the next one
  void drop(const std::string& key);

 private:
  struct Entry { Tex tex; uint64_t used = 0; };
  size_t most_;
  uint64_t clock_ = 0;
  std::unordered_map<std::string, Entry> all_;
};

class Renderer {
 public:
  using Tex = cabin::Tex;
  bool init(std::string* err);
  void overlay(int w, int h);  // following sprites draw in pixels, no depth
  void sprite(GLuint tex, float x, float y, float w, float h, float alpha = 1, float turn = 0);  // turn: around its middle, clockwise
  void blitFit(GLuint tex, int texW, int texH, int w, int h);  // letterboxed, no 3D

  Tex text(const std::string& s, int px, bool pill = false);  // cached; in pills, [X] is drawn as a key
  // A list to choose from. Repainted only when it changes.
  struct Card { std::string title; std::vector<std::string> rows; int sel = -1; bool typing = false; };
  Tex card(const Card& c, float scale);
  int cardRow(float y, float scale) const;  // which row is at this height, -1 for the title
  // iconPath: SVG or PNG, "" draws a disc. Cached.
  void icon(Tex& t, int px, const std::string& path);                 // SVG or PNG file
  void pixels(Tex& t, int w, int h, const std::vector<uint32_t>& argb);  // straight alpha
  Tex caseCover(const std::string& title, V3 color, const std::string& tag, const std::string& iconPath);
  void paint(Tex& t, int w, int h, const std::function<void(cairo_t*)>& f);  // creates or updates

 private:
  GLuint prog_ = 0, vao_ = 0;
  GLint uRect_, uMul_, uTurn_;
  int w_ = 1, h_ = 1;
  Tex card_;
  std::string cardKey_;
  bool sharp_ = false;  // textures seen at an angle may stay sharp
  TexCache texts_{1500}, covers_{480};  // window titles can churn without bound; they must not cost the covers
};

// Drawing helpers for panels.
void rounded(cairo_t* c, double x, double y, double w, double h, double r);
void glassPanel(cairo_t* c, double w, double h, double r);
PangoLayout* layoutFor(cairo_t* c, const std::string& s, int px, bool bold = true);
bool drawIcon(cairo_t* c, const std::string& path, double x, double y, double size);  // SVG, PNG or JPEG XL

V3 hashColor(const std::string& s);
bool savePng(const std::string& path, int w, int h);  // reads the bound framebuffer

}  // namespace cabin
