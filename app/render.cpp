#include "render.h"

#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>
#include <png.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <vector>

namespace cabin {
namespace {

const char* kBoxVS = R"(#version 300 es
uniform mat4 vp; uniform vec3 center,size; out vec3 wp; out vec3 n;
void main(){
  int f=gl_VertexID/6, c=gl_VertexID%6;
  vec2 q=vec2(c==1||c==2||c==4?1.:-1., c==2||c==4||c==5?1.:-1.);
  float s=(f&1)==1?1.:-1.; int a=f/2;
  vec3 p=a==0?vec3(s,q):a==1?vec3(q.x,s,q.y):vec3(q,s);
  n=a==0?vec3(s,0,0):a==1?vec3(0,s,0):vec3(0,0,s);
  wp=center+p*size*.5; gl_Position=vp*vec4(wp,1);
})";
const char* kBoxFS = R"(#version 300 es
precision highp float; in vec3 wp; in vec3 n; out vec4 o;
uniform vec3 color,tvPos,center,size; uniform int mat; uniform sampler2D tv;
float h(vec2 p){return fract(sin(dot(p,vec2(127.1,311.7)))*43758.5453);}
vec3 lamp(vec3 p,vec3 c){vec3 d=p-wp;float r=dot(d,d);return c*max(dot(n,d)/sqrt(r),0.)/(1.+.6*r);}
void main(){
  vec3 c=color;
  if(mat==2){o=vec4(c,1);return;}
  if(mat==1){ // planks along the long in-plane axis
    vec2 u=abs(n.y)>.5?wp.zx:abs(n.x)>.5?wp.yz:wp.yx;
    float row=floor(u.x/.16); vec2 b=vec2(row,floor((u.y+h(vec2(row,3.))*1.7)/1.7));
    float grain=h(floor(vec2(u.x*160.,u.y*5.+b.y*9.)));
    float e=fract(u.x/.16); float seam=smoothstep(0.,.04,e)*smoothstep(1.,.96,e);
    c*=mix(.78,1.12,h(b))*mix(.94,1.04,grain)*mix(.6,1.,seam);
  }
  vec3 l=mix(vec3(.20,.16,.13),vec3(.46,.44,.43),n.y*.5+.5);
  l+=vec3(1.,.86,.66)*.42*max(dot(n,normalize(vec3(-.35,.8,-.45))),0.);
  l+=lamp(vec3(0,2.7,.6),vec3(1.5,1.1,.75))+lamp(vec3(4.6,2.1,-2.1),vec3(1.5,.95,.5))+lamp(vec3(5.4,1.9,2.4),vec3(.35,.8,.5));
  if(wp.z<-4.1) l+=vec3(.5,.5,.42);
  vec3 g=textureLod(tv,vec2(.5),20.).rgb; l+=lamp(tvPos,g*g*4.);
  vec3 d=abs(wp-center)/(size*.5+1e-4); d=mix(d,vec3(0),abs(n));
  c*=mix(1.,.86,pow(max(d.x,max(d.y,d.z)),16.));
  vec3 x=c*c*l; x=x/(x+.75)*1.6; o=vec4(sqrt(clamp(x,0.,1.)),1);
})";
const char* kQuadVS = R"(#version 300 es
uniform mat4 vp; uniform vec3 c,r,u; out vec2 uv;
void main(){vec2 p=vec2(gl_VertexID&1,(gl_VertexID>>1)&1);uv=vec2(p.x,1.-p.y);
 gl_Position=vp*vec4(c+r*(p.x*2.-1.)+u*(p.y*2.-1.),1);})";
const char* kQuadFS = R"(#version 300 es
precision mediump float; in vec2 uv; uniform sampler2D t; uniform vec4 mul; out vec4 o;
void main(){o=texture(t,uv)*mul;})";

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

void rounded(cairo_t* c, double x, double y, double w, double h, double r) {
  cairo_new_sub_path(c);
  cairo_arc(c, x + w - r, y + r, r, -M_PI / 2, 0);
  cairo_arc(c, x + w - r, y + h - r, r, 0, M_PI / 2);
  cairo_arc(c, x + r, y + h - r, r, M_PI / 2, M_PI);
  cairo_arc(c, x + r, y + r, r, M_PI, 1.5 * M_PI);
  cairo_close_path(c);
}

PangoLayout* layoutFor(cairo_t* c, const std::string& s, int px) {
  PangoLayout* l = pango_cairo_create_layout(c);
  PangoFontDescription* d = pango_font_description_from_string("Sans Bold");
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
  } else if (RsvgHandle* r = rsvg_handle_new_from_file(path.c_str(), nullptr)) {
    RsvgRectangle box{x, y, size, size};
    ok = rsvg_handle_render_document(r, c, &box, nullptr);
    g_object_unref(r);
  }
  cairo_restore(c);
  return ok;
}

}  // namespace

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

bool Renderer::init(std::string* err) {
  boxProg_ = link(kBoxVS, kBoxFS, err);
  quadProg_ = link(kQuadVS, kQuadFS, err);
  if (!boxProg_ || !quadProg_) return false;
  auto b = [&](const char* n) { return glGetUniformLocation(boxProg_, n); };
  auto q = [&](const char* n) { return glGetUniformLocation(quadProg_, n); };
  bVP_ = b("vp"), bCenter_ = b("center"), bSize_ = b("size"), bColor_ = b("color"), bMat_ = b("mat"), bTv_ = b("tv"), bTvPos_ = b("tvPos");
  qVP_ = q("vp"), qC_ = q("c"), qR_ = q("r"), qU_ = q("u"), qMul_ = q("mul");
  glGenVertexArrays(1, &vao_);
  return true;
}

void Renderer::begin(const Camera& c, int w, int h, float fovY, GLuint tv, V3 tvPos) {
  float f = 1 / std::tan(fovY / 2), a = float(w) / float(h), n = 0.03f, r = 60;
  float sy = std::sin(c.yaw), cy = std::cos(c.yaw), sp = std::sin(c.pitch), cp = std::cos(c.pitch);
  V3 R{cy, 0, sy}, F = c.forward(), U{-sy * sp, cp, cy * sp};
  auto dot = [](V3 p, V3 q) { return p.x * q.x + p.y * q.y + p.z * q.z; };
  float view[16] = {R.x, U.x, -F.x, 0, R.y, U.y, -F.y, 0, R.z, U.z, -F.z, 0, -dot(R, c.pos), -dot(U, c.pos), dot(F, c.pos), 1};
  for (int i = 0; i < 4; ++i) {
    float* v = view + i * 4;
    vp_[i * 4] = v[0] * f / a;
    vp_[i * 4 + 1] = v[1] * f;
    vp_[i * 4 + 2] = v[2] * (r + n) / (n - r) + v[3] * 2 * r * n / (n - r);
    vp_[i * 4 + 3] = -v[2];
  }
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w, h);
  glClearColor(0.62f, 0.76f, 0.86f, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glBindVertexArray(vao_);
  glUseProgram(boxProg_);
  glUniformMatrix4fv(bVP_, 1, GL_FALSE, vp_);
  glUniform1i(bTv_, 1);
  glUniform3f(bTvPos_, tvPos.x, tvPos.y, tvPos.z);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, tv);
  glActiveTexture(GL_TEXTURE0);
}

void Renderer::box(V3 c, V3 s, V3 col, Material m) {
  glUseProgram(boxProg_);
  glUniform3f(bCenter_, c.x, c.y, c.z);
  glUniform3f(bSize_, s.x, s.y, s.z);
  glUniform3f(bColor_, col.x, col.y, col.z);
  glUniform1i(bMat_, m);
  glDrawArrays(GL_TRIANGLES, 0, 36);
}

void Renderer::quad(GLuint tex, V3 c, V3 r, V3 u, float k, float a) {
  glUseProgram(quadProg_);
  glUniformMatrix4fv(qVP_, 1, GL_FALSE, vp_);
  glUniform3f(qC_, c.x, c.y, c.z);
  glUniform3f(qR_, r.x, r.y, r.z);
  glUniform3f(qU_, u.x, u.y, u.z);
  glUniform4f(qMul_, k, k, k, a);
  glBindTexture(GL_TEXTURE_2D, tex);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Renderer::overlay(int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glViewport(0, 0, w, h);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(vao_);
  float m[16] = {2.f / w, 0, 0, 0, 0, -2.f / h, 0, 0, 0, 0, 1, 0, -1, 1, 0, 1};
  std::copy(m, m + 16, vp_);
}

void Renderer::sprite(GLuint tex, float x, float y, float w, float h, float a) {
  quad(tex, {x + w / 2, y + h / 2, 0}, {w / 2, 0, 0}, {0, -h / 2, 0}, a, a);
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
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  cairo_surface_destroy(s);
  t.w = w;
  t.h = h;
}

Renderer::Tex Renderer::text(const std::string& s, int px, bool pill) {
  std::string key = std::to_string(px) + (pill ? "p" : "t") + s;
  if (auto it = cache_.find(key); it != cache_.end()) return it->second;
  if (cache_.size() > 1500) {  // window titles can churn without bound
    for (auto& [k, t] : cache_) glDeleteTextures(1, &t.id);
    cache_.clear();
  }
  int w = 1, h = 1, pad = pill ? px * 2 / 3 : 2;
  cairo_surface_t* probe = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  cairo_t* pc = cairo_create(probe);
  PangoLayout* l = layoutFor(pc, s, px);
  pango_layout_get_pixel_size(l, &w, &h);
  g_object_unref(l);
  cairo_destroy(pc);
  cairo_surface_destroy(probe);
  Tex t;
  paint(t, std::min(w, 2048) + pad * 2, h + pad, [&](cairo_t* c) {
    if (pill) {
      rounded(c, 0, 0, std::min(w, 2048) + pad * 2, h + pad, (h + pad) / 2.0);
      cairo_set_source_rgba(c, 0.07, 0.05, 0.04, 0.82);
      cairo_fill(c);
    }
    cairo_set_source_rgb(c, 1, 0.97, 0.9);
    cairo_move_to(c, pad, pad / 2.0);
    PangoLayout* t2 = layoutFor(c, s, px);
    pango_cairo_show_layout(c, t2);
    g_object_unref(t2);
  });
  return cache_[key] = t;
}

Renderer::Tex Renderer::caseCover(const std::string& title, V3 col, const std::string& tag, const std::string& icon) {
  std::string key = "c" + tag + "\n" + title;
  if (auto it = cache_.find(key); it != cache_.end()) return it->second;
  Tex t;
  paint(t, 192, 256, [&](cairo_t* c) {
    cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 192, 256);
    cairo_pattern_add_color_stop_rgb(g, 0, col.x, col.y, col.z);
    cairo_pattern_add_color_stop_rgb(g, 1, col.x * 0.45, col.y * 0.45, col.z * 0.45);
    cairo_set_source(c, g);
    cairo_paint(c);
    cairo_pattern_destroy(g);
    if (icon.empty() || !drawIcon(c, icon, 50, 118, 108)) {
      cairo_set_source_rgba(c, 1, 1, 1, 0.16);
      cairo_arc(c, 103, 172, 56, 0, 2 * M_PI);
      cairo_arc_negative(c, 103, 172, 14, 2 * M_PI, 0);
      cairo_fill(c);
    }
    cairo_set_source_rgba(c, 0, 0, 0, 0.45);
    cairo_rectangle(c, 0, 0, 14, 256);
    cairo_fill(c);
    cairo_set_source_rgb(c, 1, 1, 1);
    cairo_move_to(c, 24, 14);
    PangoLayout* l = layoutFor(c, title, 27);
    pango_layout_set_width(l, 158 * PANGO_SCALE);
    pango_layout_set_height(l, 100 * PANGO_SCALE);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_cairo_show_layout(c, l);
    g_object_unref(l);
    if (!tag.empty()) {
      cairo_set_source_rgba(c, 0, 0, 0, 0.6);
      cairo_arc(c, 164, 228, 23, 0, 2 * M_PI);
      cairo_fill(c);
      cairo_set_source_rgb(c, 1, 1, 1);
      l = layoutFor(c, tag, 32);
      int tw, th;
      pango_layout_get_pixel_size(l, &tw, &th);
      cairo_move_to(c, 164 - tw / 2.0, 228 - th / 2.0);
      pango_cairo_show_layout(c, l);
      g_object_unref(l);
    }
  });
  return cache_[key] = t;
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
