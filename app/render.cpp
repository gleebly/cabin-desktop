#include "render.h"

#include <jxl/decode.h>
#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>
#include <png.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "words.h"

namespace cabin {
namespace {

const char* kQuadVS = R"(#version 300 es
uniform vec4 rect; out vec2 uv;
void main(){uv=vec2(gl_VertexID&1,(gl_VertexID>>1)&1);gl_Position=vec4(rect.xy+rect.zw*uv,0,1);})";
const char* kQuadFS = R"(#version 300 es
precision mediump float; in vec2 uv; uniform sampler2D t; uniform float mul; uniform vec2 turn; out vec4 o;
void main(){vec2 q=uv-.5;o=texture(t,vec2(q.x*turn.x+q.y*turn.y,q.y*turn.x-q.x*turn.y)+.5)*mul;})";

GLuint link(const char* vs, const char* fs, std::string* err) {
  GLuint p = glCreateProgram();
  for (auto [type, src] : {std::pair{GL_VERTEX_SHADER, vs}, std::pair{GL_FRAGMENT_SHADER, fs}}) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      char log[2048];
      glGetShaderInfoLog(s, sizeof log, nullptr, log);
      *err = log;
      return 0;
    }
    glAttachShader(p, s);
    glDeleteShader(s);
  }
  glLinkProgram(p);
  GLint ok;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) *err = "link failed";
  return ok ? p : 0;
}

}  // namespace

// JPEG XL to cairo's premultiplied pixels; empty if it cannot be read.
static std::vector<uint32_t> readJxl(const std::string& path, int* w, int* h) {
  std::ifstream f(path, std::ios::binary);
  std::vector<uint8_t> in((std::istreambuf_iterator<char>(f)), {}), out;
  if (in.empty()) return {};
  std::unique_ptr<JxlDecoder, decltype(&JxlDecoderDestroy)> d(JxlDecoderCreate(nullptr), JxlDecoderDestroy);
  JxlDecoderSubscribeEvents(d.get(), JXL_DEC_BASIC_INFO | JXL_DEC_FULL_IMAGE);
  JxlDecoderSetInput(d.get(), in.data(), in.size()), JxlDecoderCloseInput(d.get());
  const JxlPixelFormat fmt{4, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0};
  for (;;) {
    JxlDecoderStatus st = JxlDecoderProcessInput(d.get());
    if (st == JXL_DEC_BASIC_INFO) {
      JxlBasicInfo i;
      if (JxlDecoderGetBasicInfo(d.get(), &i) != JXL_DEC_SUCCESS || !i.xsize || !i.ysize || i.xsize > 1024 || i.ysize > 1024) return {};
      *w = int(i.xsize), *h = int(i.ysize);
    } else if (st == JXL_DEC_NEED_IMAGE_OUT_BUFFER) {
      out.resize(size_t(*w) * size_t(*h) * 4);
      if (JxlDecoderSetImageOutBuffer(d.get(), &fmt, out.data(), out.size()) != JXL_DEC_SUCCESS) return {};
    } else if (st == JXL_DEC_FULL_IMAGE) {
      break;
    } else {
      return {};
    }
  }
  std::vector<uint32_t> px(out.size() / 4);
  for (size_t k = 0; k < px.size(); ++k) {
    uint32_t a = out[k * 4 + 3];
    px[k] = a << 24 | (out[k * 4] * a / 255) << 16 | (out[k * 4 + 1] * a / 255) << 8 | (out[k * 4 + 2] * a / 255);
  }
  return px;
}

void rounded(cairo_t* c, double x, double y, double w, double h, double r) {
  cairo_new_sub_path(c);
  cairo_arc(c, x + w - r, y + r, r, -M_PI / 2, 0);
  cairo_arc(c, x + w - r, y + h - r, r, 0, M_PI / 2);
  cairo_arc(c, x + r, y + h - r, r, M_PI / 2, M_PI);
  cairo_arc(c, x + r, y + r, r, M_PI, 1.5 * M_PI);
  cairo_close_path(c);
}

void glassPanel(cairo_t* c, double w, double h, double r) {
  rounded(c, .5, .5, w - 1, h - 1, r);
  cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, h);
  cairo_pattern_add_color_stop_rgba(g, 0, .17, .13, .10, .88), cairo_pattern_add_color_stop_rgba(g, 1, .09, .07, .06, .92);
  cairo_set_source(c, g), cairo_fill_preserve(c), cairo_pattern_destroy(g);
  cairo_set_source_rgba(c, 1, .85, .65, .22), cairo_set_line_width(c, 1), cairo_stroke(c);
}

PangoLayout* layoutFor(cairo_t* c, const std::string& s, int px, bool bold) {
  PangoLayout* l = pango_cairo_create_layout(c);
  PangoFontDescription* d = pango_font_description_from_string(bold ? "Sans Bold" : "Sans Medium");
  pango_font_description_set_absolute_size(d, px * PANGO_SCALE);
  pango_layout_set_font_description(l, d);
  pango_font_description_free(d);
  pango_layout_set_text(l, s.c_str(), int(s.size()));
  return l;
}

bool drawIcon(cairo_t* c, const std::string& path, double x, double y, double size) {
  bool ok = false;
  cairo_save(c);
  if (path.size() > 4 && path.substr(path.size() - 4) == ".png") {
    cairo_surface_t* s = cairo_image_surface_create_from_png(path.c_str());
    int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
    if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS && w > 0 && h > 0) {
      double k = size / std::max(w, h);
      cairo_translate(c, x + (size - w * k) / 2, y + (size - h * k) / 2);
      cairo_scale(c, k, k);
      cairo_set_source_surface(c, s, 0, 0);
      cairo_paint(c);
      ok = true;
    }
    cairo_surface_destroy(s);
  } else if (path.ends_with(".jxl")) {  // the software catalogue's icons
    int w = 0, h = 0;
    std::vector<uint32_t> px = readJxl(path, &w, &h);
    if (!px.empty()) {
      cairo_surface_t* s = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(px.data()), CAIRO_FORMAT_ARGB32, w, h, w * 4);
      double k = size / std::max(w, h);
      cairo_translate(c, x + (size - w * k) / 2, y + (size - h * k) / 2);
      cairo_scale(c, k, k);
      cairo_set_source_surface(c, s, 0, 0), cairo_paint(c);
      cairo_surface_destroy(s);
      ok = true;
    }
  } else if (RsvgHandle* r = rsvg_handle_new_from_file(path.c_str(), nullptr)) {
    RsvgRectangle box{x, y, size, size};
    ok = rsvg_handle_render_document(r, c, &box, nullptr);
    g_object_unref(r);
  }
  cairo_restore(c);
  return ok;
}

bool Aabb::hit(V3 o, V3 d, float* t) const {
  float t0 = 0, t1 = 1e9f;
  for (auto [a, b, l, h] : {std::array{o.x, d.x, lo.x, hi.x}, std::array{o.y, d.y, lo.y, hi.y}, std::array{o.z, d.z, lo.z, hi.z}}) {
    if (std::fabs(b) < 1e-6f) {
      if (a < l || a > h) return false;
      continue;
    }
    float x = (l - a) / b, y = (h - a) / b;
    t0 = std::max(t0, std::min(x, y));
    t1 = std::min(t1, std::max(x, y));
  }
  *t = t0;
  return t0 <= t1;
}

Tex* TexCache::find(const std::string& key) {
  auto it = all_.find(key);
  if (it == all_.end()) return nullptr;
  it->second.used = ++clock_;
  return &it->second.tex;
}
Tex& TexCache::add(const std::string& key) {
  if (all_.size() >= most_) {
    std::vector<uint64_t> used;
    for (auto& [k, e] : all_) used.push_back(e.used);
    auto mid = used.begin() + long(used.size() / 2);
    std::nth_element(used.begin(), mid, used.end());
    std::erase_if(all_, [&](auto& x) { return x.second.used < *mid && (glDeleteTextures(1, &x.second.tex.id), true); });
  }
  auto& e = all_[key];
  e.used = ++clock_;
  return e.tex;
}
void TexCache::drop(const std::string& key) {
  if (auto it = all_.find(key); it != all_.end()) glDeleteTextures(1, &it->second.tex.id), all_.erase(it);
}

bool Renderer::init(std::string* err) {
  sharp_ = epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic");
  if (!(prog_ = link(kQuadVS, kQuadFS, err))) return false;
  uRect_ = glGetUniformLocation(prog_, "rect"), uMul_ = glGetUniformLocation(prog_, "mul"), uTurn_ = glGetUniformLocation(prog_, "turn");
  glGenVertexArrays(1, &vao_);
  return true;
}

void Renderer::overlay(int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w, h);
  glDisable(GL_DEPTH_TEST), glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glActiveTexture(GL_TEXTURE0);
  glBindVertexArray(vao_);
  glUseProgram(prog_);
  w_ = w, h_ = h;
}

void Renderer::sprite(GLuint tex, float x, float y, float w, float h, float a, float turn) {
  glUniform4f(uRect_, x / float(w_) * 2 - 1, 1 - y / float(h_) * 2, w / float(w_) * 2, -h / float(h_) * 2);
  glUniform1f(uMul_, a), glUniform2f(uTurn_, std::cos(turn), std::sin(turn));
  glBindTexture(GL_TEXTURE_2D, tex);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Renderer::blitFit(GLuint tex, int tw, int th, int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  overlay(w, h);
  glDisable(GL_BLEND);
  float s = std::min(float(w) / tw, float(h) / th);
  sprite(tex, (w - tw * s) / 2, (h - th * s) / 2, tw * s, th * s);
}

void Renderer::paint(Tex& t, int w, int h, const std::function<void(cairo_t*)>& f) {
  w = std::max(w, 1), h = std::max(h, 1);
  cairo_surface_t* s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  cairo_t* c = cairo_create(s);
  f(c);
  cairo_destroy(c);
  cairo_surface_flush(s);
  if (!t.id) glGenTextures(1, &t.id);
  glBindTexture(GL_TEXTURE_2D, t.id);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, cairo_image_surface_get_stride(s) / 4);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_BGRA_EXT, w, h, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, cairo_image_surface_get_data(s));
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
  glGenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  if (sharp_) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 8);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  cairo_surface_destroy(s);
  t.w = w;
  t.h = h;
}

Renderer::Tex Renderer::text(const std::string& s, int px, bool pill) {
  std::string key = std::to_string(px) + (pill ? "p" : "t") + s;
  if (Tex* t = texts_.find(key)) return *t;
  std::vector<Piece> pieces;
  if (pill) pieces = keyPieces(s);
  else pieces.push_back({s, false});
  int w = 0, h = 1, pad = pill ? px * 4 / 5 : 2, kp = px * 2 / 5;
  cairo_surface_t* probe = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  cairo_t* pc = cairo_create(probe);
  for (auto& p : pieces) {
    PangoLayout* l = layoutFor(pc, p.s, px, !pill);
    int ph;
    pango_layout_get_pixel_size(l, &p.w, &ph);
    w += p.w + (p.key ? kp * 2 : 0), h = std::max(h, ph);
    g_object_unref(l);
  }
  cairo_destroy(pc);
  cairo_surface_destroy(probe);
  w = std::clamp(w, 1, 2048);
  Tex& t = texts_.add(key);
  paint(t, w + pad * 2, h + pad, [&](cairo_t* c) {
    if (pill) glassPanel(c, w + pad * 2, h + pad, (h + pad) / 2.0);
    double x = pad;
    for (auto& p : pieces) {
      if (p.key) {
        rounded(c, x, pad / 2.0 - px * .08, p.w + kp * 2, h + px * .16, px * .3);
        cairo_set_source_rgba(c, 1, .93, .80, .95), cairo_fill(c);
        x += kp;
      }
      if (p.key) cairo_set_source_rgb(c, .16, .11, .07);
      else cairo_set_source_rgb(c, 1, .97, .92);
      cairo_move_to(c, x, pad / 2.0);
      PangoLayout* l = layoutFor(c, p.s, px, !pill || p.key);
      pango_cairo_show_layout(c, l);
      g_object_unref(l);
      x += p.w + (p.key ? kp : 0);
    }
  });
  return t;
}

int Renderer::cardRow(float y, float s) const { return y < 71 * s ? -1 : int((y - 71 * s) / (46 * s)); }

Renderer::Tex Renderer::card(const Card& k, float s) {
  std::string key = std::to_string(s) + k.title + '\n' + std::to_string(k.sel) + (k.typing ? "t" : "");
  for (auto& r : k.rows) key += '\n' + r;
  if (key == cardKey_) return card_;
  cardKey_ = key;
  double w = 600 * s, pad = 14 * s, head = 64 * s, row = 46 * s, h = head + double(k.rows.size()) * row + (k.rows.empty() ? 0 : pad);
  paint(card_, int(w), int(h), [&](cairo_t* c) {
    glassPanel(c, w, h, 20 * s);
    auto put = [&](const std::string& t, int px, bool bold, double x, double y, double wide) {
      PangoLayout* l = layoutFor(c, t, px, bold);
      pango_layout_set_width(l, int(wide * PANGO_SCALE)), pango_layout_set_height(l, -1), pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
      int th;
      pango_layout_get_pixel_size(l, nullptr, &th);
      cairo_move_to(c, x, y - th / 2.0);
      pango_cairo_show_layout(c, l);
      g_object_unref(l);
    };
    double x = pad * 1.8;
    if (k.typing) {  // magnifying glass
      cairo_set_source_rgba(c, 1, .80, .50, .95), cairo_set_line_width(c, 2.6 * s);
      cairo_arc(c, x + 8 * s, head / 2 - 2 * s, 7.5 * s, 0, 2 * M_PI), cairo_stroke(c);
      cairo_move_to(c, x + 13.5 * s, head / 2 + 3.5 * s), cairo_line_to(c, x + 20 * s, head / 2 + 10 * s), cairo_stroke(c);
      x += 34 * s;
    }
    bool hint = k.typing && k.title.empty();
    cairo_set_source_rgba(c, 1, .97, .92, hint ? .5 : 1);
    put(hint ? "Type to find an app" : k.title + (k.typing ? "▏" : ""), int(23 * s), !k.typing, x, head / 2, w - x - pad);
    cairo_set_source_rgba(c, 1, .9, .75, .14), cairo_rectangle(c, pad, head - s, w - pad * 2, s), cairo_fill(c);
    for (size_t i = 0; i < k.rows.size(); ++i) {
      double y = head + pad / 2 + double(i) * row;
      bool on = int(i) == k.sel;
      if (on) {
        rounded(c, pad * .7, y + 2 * s, w - pad * 1.4, row - 4 * s, 11 * s);
        cairo_set_source_rgba(c, .96, .66, .33, .26), cairo_fill_preserve(c);
        cairo_set_source_rgba(c, 1, .78, .48, .55), cairo_set_line_width(c, s), cairo_stroke(c);
      }
      cairo_set_source_rgba(c, 1, .97, .92, on ? 1 : .80);
      put(k.rows[i], int(19 * s), on, pad * 1.8, y + row / 2, w - pad * 3.6);
    }
  });
  return card_;
}

Renderer::Tex Renderer::caseCover(const std::string& title, V3 col, const std::string& tag, const std::string& icon) {
  std::string key = tag + '\n' + title + '\n' + icon;
  if (Tex* t = covers_.find(key)) return *t;
  Tex& t = covers_.add(key);
  constexpr double W = 228, H = 320;
  paint(t, int(W), int(H), [&](cairo_t* c) {
    cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, W * .6, H);
    cairo_pattern_add_color_stop_rgb(g, 0, std::min(1.f, col.x * 1.25f), std::min(1.f, col.y * 1.25f), std::min(1.f, col.z * 1.25f));
    cairo_pattern_add_color_stop_rgb(g, 1, col.x * .42, col.y * .42, col.z * .42);
    cairo_set_source(c, g), cairo_paint(c), cairo_pattern_destroy(g);
    cairo_set_source_rgba(c, 1, 1, 1, .07);  // sweeping bands
    for (int i = 0; i < 3; ++i) cairo_arc(c, W * 1.05, H * .12, 120 + i * 62, 0, 2 * M_PI), cairo_fill(c);
    g = cairo_pattern_create_radial(W / 2 + 5, 122, 10, W / 2 + 5, 122, 104);
    cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, .38), cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0);
    cairo_set_source(c, g), cairo_paint(c), cairo_pattern_destroy(g);
    if (icon.empty() || !drawIcon(c, icon, W / 2 + 5 - 66, 56, 132)) {
      cairo_set_source_rgba(c, 1, 1, 1, .3);
      cairo_arc(c, W / 2 + 5, 122, 60, 0, 2 * M_PI), cairo_arc_negative(c, W / 2 + 5, 122, 15, 2 * M_PI, 0), cairo_fill(c);
    }
    cairo_set_source_rgba(c, .05, .04, .05, .62), cairo_rectangle(c, 0, 222, W, H - 222), cairo_fill(c);
    cairo_set_source_rgb(c, 1, 1, 1);
    PangoLayout* l = layoutFor(c, title, 29);
    pango_layout_set_width(l, int((W - 30) * PANGO_SCALE)), pango_layout_set_height(l, -2);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR), pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END), pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
    int th;
    pango_layout_get_pixel_size(l, nullptr, &th);
    cairo_move_to(c, 20, 222 + (H - 222 - th) / 2);
    pango_cairo_show_layout(c, l);
    g_object_unref(l);
    cairo_set_source_rgba(c, 0, 0, 0, .38), cairo_rectangle(c, 0, 0, 11, H), cairo_fill(c);  // hinge
    cairo_set_source_rgba(c, 1, 1, 1, .25), cairo_rectangle(c, 11, 0, 2, H), cairo_fill(c);
    g = cairo_pattern_create_linear(0, 0, W, H * .7);  // light on the plastic
    for (auto [at, al] : {std::pair{0., .20}, std::pair{.30, .05}, std::pair{.305, 0.}, std::pair{1., 0.}}) cairo_pattern_add_color_stop_rgba(g, at, 1, 1, 1, al);
    cairo_set_source(c, g), cairo_paint(c), cairo_pattern_destroy(g);
    if (!tag.empty()) {
      cairo_set_source_rgba(c, .10, .62, .34, 1), cairo_arc(c, W - 32, 32, 24, 0, 2 * M_PI), cairo_fill(c);
      cairo_set_source_rgb(c, 1, 1, 1);
      l = layoutFor(c, tag, 33);
      int tw;
      pango_layout_get_pixel_size(l, &tw, &th);
      cairo_move_to(c, W - 32 - tw / 2.0, 32 - th / 2.0);
      pango_cairo_show_layout(c, l);
      g_object_unref(l);
    }
  });
  return t;
}

void Renderer::icon(Tex& t, int px, const std::string& path) {
  paint(t, px, px, [&](cairo_t* c) { drawIcon(c, path, 0, 0, px); });
}
void Renderer::pixels(Tex& t, int w, int h, const std::vector<uint32_t>& argb) {
  std::vector<uint32_t> pm(argb.size());
  for (size_t i = 0; i < argb.size(); ++i) {
    uint32_t p = argb[i], a = p >> 24;
    auto mul = [&](int sh) { return ((p >> sh & 255) * a / 255) << sh; };
    pm[i] = a << 24 | mul(16) | mul(8) | mul(0);
  }
  paint(t, w, h, [&](cairo_t* c) {
    cairo_surface_t* s = cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(pm.data()), CAIRO_FORMAT_ARGB32, w, h, w * 4);
    cairo_set_source_surface(c, s, 0, 0);
    cairo_paint(c);
    cairo_set_source_rgb(c, 0, 0, 0);  // drop the reference to our pixels
    cairo_surface_destroy(s);
  });
}

V3 hashColor(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) h = (h ^ c) * 16777619u;
  float a = float(h % 360) / 57.2958f;
  auto ch = [&](float p) { return 0.48f + 0.27f * std::cos(a + p); };
  return {ch(0), ch(2.09f), ch(4.19f)};
}

bool savePng(const std::string& path, int w, int h) {
  std::vector<uint8_t> px(size_t(w) * h * 4);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
  png_image im{};
  im.version = PNG_IMAGE_VERSION;
  im.width = w;
  im.height = h;
  im.format = PNG_FORMAT_RGBA;
  return png_image_write_to_file(&im, path.c_str(), 0, px.data(), -w * 4, nullptr);  // GL rows are bottom-up
}

}  // namespace cabin
