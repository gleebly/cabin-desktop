#include "scene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "room.h"
#include "shaders.h"

namespace cabin {
namespace {

constexpr float kNear = .03f, kFar = 90;
constexpr int kSunMap = 2048, kLampMap = 1024, kGi[3] = {26, 8, 17}, kMaxBoxes = 320;

GLuint program(std::initializer_list<std::pair<GLenum, std::string>> parts, std::string* err) {
  GLuint p = glCreateProgram();
  char log[2048] = "";
  GLint ok;
  for (auto& [type, src] : parts) {
    GLuint s = glCreateShader(type);
    const char* c = src.c_str();
    glShaderSource(s, 1, &c, nullptr);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
      glGetShaderInfoLog(s, sizeof log, nullptr, log);
      *err = std::string("shader: ") + log;
      return 0;
    }
    glAttachShader(p, s);
    glDeleteShader(s);
  }
  glLinkProgram(p);
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    glGetProgramInfoLog(p, sizeof log, nullptr, log);
    *err = std::string("shader link: ") + log;
    return 0;
  }
  return p;
}

// Column-major 4x4 matrices.
void mul(const float* a, const float* b, float* o) {
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r) o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}
void lookAlong(V3 p, V3 f, V3 r, float* o) {  // r: what is to the right
  V3 u = cross(r, f);
  float m[16] = {r.x, u.x, -f.x, 0, r.y, u.y, -f.y, 0, r.z, u.z, -f.z, 0, -dot(r, p), -dot(u, p), dot(f, p), 1};
  std::copy(m, m + 16, o);
}
void lookAlong(V3 p, V3 f, float* o) { lookAlong(p, f, unit(cross(f, std::fabs(f.y) > .95f ? V3{0, 0, -1} : V3{0, 1, 0})), o); }
void perspective(float fx, float fy, float n, float f, float* o) {
  float m[16] = {fx, 0, 0, 0, 0, fy, 0, 0, 0, 0, (f + n) / (n - f), -1, 0, 0, 2 * f * n / (n - f), 0};
  std::copy(m, m + 16, o);
}
void set(float* o, V3 v, float w = 0) { o[0] = v.x, o[1] = v.y, o[2] = v.z, o[3] = w; }

GLuint texture2D(GLenum fmt, int w, int h, GLenum filter) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexStorage2D(GL_TEXTURE_2D, 1, fmt, w, h);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GLint(filter));
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GLint(filter));
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return t;
}
GLuint framebuffer(GLuint tex) {
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  return f;
}
void shadowTexture(GLenum target) {
  glTexParameteri(target, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
  glTexParameteri(target, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
  for (GLenum p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(target, p, GL_LINEAR);
  for (GLenum p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(target, p, GL_CLAMP_TO_EDGE);
}

bool complete() { return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE; }
bool canDraw(GLenum fmt) {  // into textures of this kind
  GLuint t = texture2D(fmt, 4, 4, GL_NEAREST), f = framebuffer(t);
  bool ok = complete();
  glBindFramebuffer(GL_FRAMEBUFFER, 0), glDeleteFramebuffers(1, &f), glDeleteTextures(1, &t);
  return ok;
}

// room.h for the shaders.
std::string measures() {
  std::string s;
  auto num = [](float v) { char b[32]; std::snprintf(b, sizeof b, "%.6f", double(v)); return std::string(b); };
  auto one = [&](const char* n, float v) { s += std::string("const float ") + n + "=" + num(v) + ";\n"; };
  auto vec = [&](const char* n, V3 v) { s += std::string("const vec3 ") + n + "=vec3(" + num(v.x) + "," + num(v.y) + "," + num(v.z) + ");\n"; };
  one("X0", kX0), one("X1", kX1), one("Z0", kZ0), one("Z1", kZ1), one("CEIL", kCeil);
  vec("SHELF", {kShelfX, kShelfZ, kShelfZ + kBays * kBayW});  // x, and from where to where in z
  vec("PATIO", kPatio), vec("COMPUTER", kComputer), vec("KEEPER", kKeeper);
  return s;
}

}  // namespace

V3 Scene::sunDirection(float hour) {  // up at 5:30 on the right, down at 19:00 on the left
  float a = (hour - 5.5f) / 13.5f * 3.14159265f;
  return {std::cos(a), std::sin(a) * .83f, -std::fabs(std::sin(a)) * .56f};
}

bool Scene::init(const Mesh& room, std::string* err) {
  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major), glGetIntegerv(GL_MINOR_VERSION, &minor);
  if (major * 10 + minor < 31) { *err = "Cabin needs OpenGL ES 3.1 or newer"; return false; }
  if (!canDraw(GL_RGBA16F) || !canDraw(GL_R11F_G11F_B10F)) { *err = "This graphics card or its driver cannot draw in high precision (GL_EXT_color_buffer_float), which Cabin needs"; return false; }
  const std::string common = kHead + measures() + kCommon, light = kLight, shade = kShade;
  auto full = [&](const char* fs) { return program({{GL_VERTEX_SHADER, common + kFullVS}, {GL_FRAGMENT_SHADER, common + fs}}, err); };
  if (!(mesh_ = program({{GL_VERTEX_SHADER, common + kMeshVS}, {GL_FRAGMENT_SHADER, common + light + shade + kMeshFS}}, err)) ||
      !(hull_ = program({{GL_VERTEX_SHADER, common + kMeshVS}, {GL_FRAGMENT_SHADER, kDepthFS}}, err)) ||
      !(depth_ = program({{GL_VERTEX_SHADER, kDepthVS}, {GL_FRAGMENT_SHADER, kDepthFS}}, err)) ||
      !(sky_ = program({{GL_VERTEX_SHADER, common + kSkyVS}, {GL_FRAGMENT_SHADER, common + kSkyFS}}, err)) ||
      !(pic_ = program({{GL_VERTEX_SHADER, common + kPicVS}, {GL_FRAGMENT_SHADER, common + light + shade + kPicFS}}, err)) ||
      !(bounce_ = program({{GL_COMPUTE_SHADER, common + light + kBounceCS}}, err)) ||
      !(ao_ = full(kAoFS)) || !(mirror_ = full(kMirrorFS)) || !(soft_ = full(kSoftFS)) || !(blur_ = full(kBlurFS)) || !(down_ = full(kDownFS)) || !(up_ = full(kUpFS)) || !(post_ = full(kPostFS)))
    return false;
  const char* names[] = {"pc", "pr", "pu", "look", "gain"};
  for (int i = 0; i < 5; ++i) uPic_[i] = glGetUniformLocation(pic_, names[i]);
  uPic_[5] = glGetUniformLocation(pic_, "bend"), uPose_[0] = glGetUniformLocation(hull_, "pose"), uPose_[1] = glGetUniformLocation(mesh_, "pose");
  uDepthVp_ = glGetUniformLocation(depth_, "m");
  uBounce_[0] = glGetUniformLocation(bounce_, "count"), uBounce_[1] = glGetUniformLocation(bounce_, "round_"), uBounce_[2] = glGetUniformLocation(bounce_, "keep");
  uSoftStep_ = glGetUniformLocation(soft_, "step_"), uBlurStep_ = glGetUniformLocation(blur_, "step_");
  uDown_[0] = glGetUniformLocation(down_, "first"), uUp_ = glGetUniformLocation(up_, "k");
  uPart_ = glGetUniformLocation(post_, "part"), uWhole_ = glGetUniformLocation(post_, "whole");
  glGenVertexArrays(1, &empty_);
  upload(room_, room, GL_STATIC_DRAW);

  // The largest boxes matter most if there are too many.
  std::vector<Blocker> b = room.blockers;
  auto size = [](const Blocker& x) { return (x.s.x * x.s.y + x.s.y * x.s.z + x.s.z * x.s.x) * (x.glow ? 8 : 1); };
  std::sort(b.begin(), b.end(), [&](auto& x, auto& y) { return size(x) > size(y); });
  boxes_ = std::min(int(b.size()), kMaxBoxes);
  std::vector<float> data(size_t(kMaxBoxes) * 12);
  for (int i = 0; i < boxes_; ++i) set(&data[size_t(i) * 4], b[size_t(i)].c, b[size_t(i)].glow), set(&data[size_t(kMaxBoxes + i) * 4], b[size_t(i)].s), set(&data[size_t(2 * kMaxBoxes + i) * 4], b[size_t(i)].col);
  glGenBuffers(1, &boxUbo_), glBindBuffer(GL_UNIFORM_BUFFER, boxUbo_), glBufferData(GL_UNIFORM_BUFFER, GLsizeiptr(data.size() * 4), data.data(), GL_STATIC_DRAW);
  glGenBuffers(1, &frameUbo_), glBindBuffer(GL_UNIFORM_BUFFER, frameUbo_), glBufferData(GL_UNIFORM_BUFFER, sizeof f_, nullptr, GL_DYNAMIC_DRAW);

  glGenTextures(1, &sunTex_), glBindTexture(GL_TEXTURE_2D, sunTex_), glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT24, kSunMap, kSunMap), shadowTexture(GL_TEXTURE_2D);
  glGenTextures(1, &lampTex_), glBindTexture(GL_TEXTURE_2D_ARRAY, lampTex_), glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT24, kLampMap, kLampMap, kLamps), shadowTexture(GL_TEXTURE_2D_ARRAY);
  glGenFramebuffers(1, &shadowFbo_);
  std::vector<float> flat(size_t(kGi[0] * kGi[1] * kGi[2]) * 4);
  for (auto& set_ : gi_)
    for (int c = 0; c < 3; ++c) {
      for (size_t i = 0; i < flat.size(); i += 4) flat[i] = std::array{.30f, .26f, .22f}[size_t(c)], flat[i + 2] = .04f;  // all there is when `simple`
      glGenTextures(1, &set_[c]), glBindTexture(GL_TEXTURE_3D, set_[c]);
      glTexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA16F, kGi[0], kGi[1], kGi[2]);
      glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, kGi[0], kGi[1], kGi[2], GL_RGBA, GL_FLOAT, flat.data());
      for (GLenum p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_3D, p, GL_LINEAR);
      for (GLenum p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R}) glTexParameteri(GL_TEXTURE_3D, p, GL_CLAMP_TO_EDGE);
    }
  return true;
}

void Scene::upload(Buffer& b, const Mesh& m, GLenum usage) {
  if (!b.vao) {
    glGenVertexArrays(1, &b.vao), glGenBuffers(1, &b.vbo), glGenBuffers(1, &b.ibo);
    glBindVertexArray(b.vao);
    glBindBuffer(GL_ARRAY_BUFFER, b.vbo), glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b.ibo);
    for (GLuint k = 0; k < 4; ++k) glEnableVertexAttribArray(k), glVertexAttribPointer(k, 3, GL_FLOAT, GL_FALSE, sizeof(Vtx), reinterpret_cast<void*>(size_t(k) * 12));
  }
  glBindVertexArray(b.vao);
  glBindBuffer(GL_ARRAY_BUFFER, b.vbo), glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(m.v.size() * sizeof(Vtx)), m.v.data(), usage);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(m.i.size() * 4), m.i.data(), usage);
  glBindVertexArray(0);
  b.n = GLsizei(m.i.size());
}
void Scene::setMoving(const Mesh& m, bool shape) {
  upload(moving_, m, GL_DYNAMIC_DRAW);
  dirty_ |= shape;
}

void Scene::resize(int w, int h) {
  Target& t = *t_;
  int want = simple ? 0 : h > 1500 ? 2 : 4;
  if (w == t.w && h == t.h) return;
  t.w = w, t.h = h, t.samples = want;
  glDeleteFramebuffers(1, &t.msFbo), glDeleteFramebuffers(1, &t.fbo), glDeleteFramebuffers(2, t.halfFbo), glDeleteFramebuffers(2, t.mirFbo), glDeleteFramebuffers(kGlowLevels, t.glowFbo);
  glDeleteRenderbuffers(1, &t.msColor), glDeleteRenderbuffers(1, &t.msDepth);
  glDeleteTextures(1, &t.color), glDeleteTextures(1, &t.depth), glDeleteTextures(2, t.half), glDeleteTextures(2, t.mir), glDeleteTextures(kGlowLevels, t.glow);
  t.msFbo = t.msColor = t.msDepth = 0;
  t.levels = simple ? 1 : std::min(7, 1 + int(std::log2(float(std::max(w, h)))));
  glGenTextures(1, &t.color), glBindTexture(GL_TEXTURE_2D, t.color), glTexStorage2D(GL_TEXTURE_2D, t.levels, GL_RGBA16F, w, h);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, t.levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR), glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  for (GLenum p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, p, GL_CLAMP_TO_EDGE);
  std::fill(t.was, t.was + 16, 0.f);
  t.depth = texture2D(GL_DEPTH_COMPONENT24, w, h, GL_NEAREST);
  t.fbo = framebuffer(t.color);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t.depth, 0);
  bool ok = complete();
  if (t.samples) {
    glGenFramebuffers(1, &t.msFbo), glBindFramebuffer(GL_FRAMEBUFFER, t.msFbo);
    glGenRenderbuffers(1, &t.msColor), glBindRenderbuffer(GL_RENDERBUFFER, t.msColor), glRenderbufferStorageMultisample(GL_RENDERBUFFER, t.samples, GL_RGBA16F, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t.msColor);
    glGenRenderbuffers(1, &t.msDepth), glBindRenderbuffer(GL_RENDERBUFFER, t.msDepth), glRenderbufferStorageMultisample(GL_RENDERBUFFER, t.samples, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.msDepth);
    if (!complete()) std::fprintf(stderr, "cabin: the GPU cannot smooth edges at %dx%d\n", w, h), t.samples = 0;
  }
  for (int i = 0; i < 2 && !simple; ++i) t.half[i] = texture2D(GL_RGBA16F, (w + 1) / 2, (h + 1) / 2, GL_LINEAR), t.halfFbo[i] = framebuffer(t.half[i]), t.mir[i] = texture2D(GL_RGBA16F, (w + 1) / 2, (h + 1) / 2, GL_LINEAR), t.mirFbo[i] = framebuffer(t.mir[i]);
  for (int i = 0; i < kGlowLevels; ++i) t.glow[i] = texture2D(GL_R11F_G11F_B10F, std::max(1, w >> (i + 1)), std::max(1, h >> (i + 1)), GL_LINEAR), t.glowFbo[i] = framebuffer(t.glow[i]), ok &= complete();
  if (!ok) std::fprintf(stderr, "cabin: the GPU cannot draw the room at %dx%d\n", w, h);
}

void Scene::light(float hour) {
  V3 s = sunDirection(hour);
  bool moon = s.y < 0;
  float day = smooth(-.02f, .42f, s.y), night = 1 - smooth(-.24f, .02f, s.y), dusk = std::max(0.f, 1 - day - night);
  V3 col = mix(V3{1, .40f, .13f}, V3{1, .95f, .87f}, smooth(0, .42f, s.y)) * (5.2f * smooth(0, .22f, s.y));
  if (moon) s = unit({-.42f, .62f, -.60f}), col = V3{.10f, .14f, .24f} * (night * .9f);
  set(f_.sunDir, unit(s)), set(f_.sunCol, col);
  f_.sky[0] = day, f_.sky[1] = dusk, f_.sky[2] = night;
  float view[16], m[16] = {};
  s = unit(s);
  lookAlong(V3{-.5f, 1, -1.5f} + s * 20, s * -1, view);
  constexpr float R = 11.5f, n = 2, f = 42;
  m[0] = m[5] = 1 / R, m[10] = -2 / (f - n), m[14] = -(f + n) / (f - n), m[15] = 1;
  mul(m, view, f_.sunM);
  for (int i = 0; i < kLamps; ++i) {
    const Lamp& l = lamps()[i];
    V3 d = unit(l.dir);
    lookAlong(l.pos, d, view);
    float k = 1 / std::tan(std::min(l.spread + .06f, 1.45f));
    perspective(k, k, .04f, 12, m);
    mul(m, view, f_.lampM[i]);
    set(f_.lampPos[i], l.pos), set(f_.lampDir[i], d, std::cos(l.spread));
    set(f_.lampCol[i], l.color * (l.outside ? 1 - day : mix(1, i == kFireLamp ? .5f : .22f, day)));
    if (i == kFireLamp) fire_ = {f_.lampCol[i][0], f_.lampCol[i][1], f_.lampCol[i][2]};
  }
}

void Scene::shadows() {
  glUseProgram(depth_);
  glBindFramebuffer(GL_FRAMEBUFFER, shadowFbo_);
  glEnable(GL_DEPTH_TEST), glDepthFunc(GL_LEQUAL), glDepthMask(GL_TRUE);
  glEnable(GL_POLYGON_OFFSET_FILL), glPolygonOffset(1.5f, 3);
  for (int i = -1; i < kLamps; ++i) {
    int s = i < 0 ? kSunMap : kLampMap;
    if (i < 0) glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, sunTex_, 0);
    else glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, lampTex_, 0, i);
    glViewport(0, 0, s, s);
    glClear(GL_DEPTH_BUFFER_BIT);
    glUniformMatrix4fv(uDepthVp_, 1, GL_FALSE, i < 0 ? f_.sunM : f_.lampM[i]);
    for (auto* b : {&room_, &moving_})
      if (b->n) glBindVertexArray(b->vao), glDrawElements(GL_TRIANGLES, b->n, GL_UNSIGNED_INT, nullptr);
  }
  glDisable(GL_POLYGON_OFFSET_FILL);
}

void Scene::bounce(int rounds) {
  glUseProgram(bounce_);
  glBindBufferBase(GL_UNIFORM_BUFFER, 1, boxUbo_);
  glUniform1i(uBounce_[0], boxes_);
  while (rounds-- > 0) {
    ++giRound_;
    glUniform1i(uBounce_[1], giRound_);
    // The first rounds carry light from wall to wall, the later ones average out noise.
    glUniform1f(uBounce_[2], giRound_ < 8 ? .25f : 1 - 1 / float(giRound_ - 5));
    for (GLuint c = 0; c < 3; ++c) {
      glActiveTexture(GL_TEXTURE4 + c), glBindTexture(GL_TEXTURE_3D, gi_[giNow_][c]);
      glBindImageTexture(c, gi_[1 - giNow_][c], 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    }
    glDispatchCompute(GLuint(kGi[0] + 3) / 4, GLuint(kGi[1] + 3) / 4, GLuint(kGi[2] + 3) / 4);
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    giNow_ = 1 - giNow_;
  }
}

void Scene::begin(const View& v) {
  t_ = &targets_[v.wide];
  Target& t = *t_;
  resize(v.w, v.h);
  const Camera& c = v.cam;
  float view[16], proj[16], rw = (v.right - v.left) / 2, uh = (v.top - v.bottom) / 2, rc = (v.right + v.left) / 2, uc = (v.top + v.bottom) / 2;
  V3 f = c.forward();
  lookAlong(c.pos, f, {std::cos(c.yaw), 0, std::sin(c.yaw)}, view);  // from the turn alone, so the picture holds still when looking straight up or down
  perspective(1 / rw, 1 / uh, kNear, kFar, proj);
  proj[8] = rc / rw, proj[9] = uc / uh;
  mul(proj, view, f_.vp);
  V3 r{view[0], view[4], view[8]}, u{view[1], view[5], view[9]};
  set(f_.eye, c.pos), set(f_.right, r * rw), set(f_.up, u * uh), set(f_.fwd, f + r * rc + u * uc);
  std::copy(t.was, t.was + 16, f_.was);
  f_.misc[0] = v.seconds, f_.misc[1] = simple, f_.misc[2] = float(v.w), f_.misc[3] = float(v.h);
  set(f_.tv, kTv), f_.tvSize[0] = kTvW / 2, f_.tvSize[1] = kTvH / 2;

  bool moved = std::fabs(v.hour - litHour_) > 1 / 60.f;  // once a minute
  bool jump = std::fabs(v.hour - litHour_) > .1f;
  if (moved) light(v.hour), litHour_ = v.hour, dirty_ = true;
  bool out = c.pos.z < kZ0 - .1f || c.pos.z > kZ1 + .2f;
  // Eyes adjust on the way out; from inside, the garden is shown darker than it would be.
  float want = out ? mix(2.6f, .42f, f_.sky[0]) : mix(2.2f, 2.75f, f_.sky[0]), dim = out ? 1 : mix(1.25f, .36f, smooth(0, 1, f_.sky[0] + f_.sky[1] * .7f));
  float dt = std::clamp(v.seconds - lastSeconds_, 0.f, .1f), step = jump || !f_.sky[3] ? 1 : 1 - std::pow(.95f, dt * 60);
  lastSeconds_ = v.seconds;
  f_.sky[3] += (want - f_.sky[3]) * step, f_.tvSize[2] += (dim - f_.tvSize[2]) * step;
  float sec = v.seconds, flicker = .86f + .07f * std::sin(sec * 9.1f + std::sin(sec * 3.7f) * 2) + .05f * std::sin(sec * 17.3f + 1) + .06f * std::sin(sec * 5.3f + std::sin(sec * 1.9f) * 3);
  set(f_.lampCol[kFireLamp], fire_ * flicker);
  glBindBufferBase(GL_UNIFORM_BUFFER, 0, frameUbo_);
  glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof f_, &f_);

  glDisable(GL_BLEND), glDisable(GL_CULL_FACE);
  if (dirty_) shadows();
  glActiveTexture(GL_TEXTURE1), glBindTexture(GL_TEXTURE_2D, v.tv);
  glActiveTexture(GL_TEXTURE2), glBindTexture(GL_TEXTURE_2D, sunTex_);
  glActiveTexture(GL_TEXTURE3), glBindTexture(GL_TEXTURE_2D_ARRAY, lampTex_);
  glActiveTexture(GL_TEXTURE8), glBindTexture(GL_TEXTURE_2D, t.mir[0]);
  if (!simple) {
    if (jump) giRound_ = 0, bounce(16);
    else if (dirty_) giRound_ = std::min(giRound_, 24);
    if (giRound_ < 72) bounce(1);
  }
  dirty_ = false;
  settling_ = (!simple && giRound_ < 72) || std::fabs(want - f_.sky[3]) > .02f;
  for (GLuint k = 0; k < 3; ++k) glActiveTexture(GL_TEXTURE4 + k), glBindTexture(GL_TEXTURE_3D, gi_[giNow_][k]);
  glActiveTexture(GL_TEXTURE0);

  glBindFramebuffer(GL_FRAMEBUFFER, t.samples ? t.msFbo : t.fbo);
  glViewport(0, 0, v.w, v.h);
  glEnable(GL_DEPTH_TEST), glDepthFunc(GL_LEQUAL);
  glClearColor(0, 0, 0, 1), glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  // Depth first, then colour only where something is in front: the light is costly to work out.
  for (GLuint prog : {hull_, mesh_}) {
    bool color = prog == mesh_;
    static_assert(sizeof v.keeper == 16 * sizeof(float));
    glUseProgram(prog), glUniform4fv(uPose_[color], 4, &v.keeper.yaw), glColorMask(color, color, color, color), glDepthMask(!color);
    for (auto* b : {&moving_, &room_})
      if (b->n) glBindVertexArray(b->vao), glDrawElements(GL_TRIANGLES, b->n, GL_UNSIGNED_INT, nullptr);
  }
  glDepthMask(GL_TRUE);
  glBindVertexArray(empty_);
  glUseProgram(sky_), glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Scene::picture(GLuint tex, V3 c, V3 r, V3 u, Look look, V3 gain, float bend) {
  glUseProgram(pic_);
  glUniform3f(uPic_[0], c.x, c.y, c.z), glUniform3f(uPic_[1], r.x, r.y, r.z), glUniform3f(uPic_[2], u.x, u.y, u.z);
  glUniform1i(uPic_[3], look), glUniform3f(uPic_[4], gain.x, gain.y, gain.z);
  const int pieces = bend ? 16 : 1;
  glUniform2f(uPic_[5], bend, float(pieces));
  if (look == Screen) glDisable(GL_BLEND);
  else glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glDepthMask(look != Glass);  // contact shadows and reflections belong to what is behind it
  glBindTexture(GL_TEXTURE_2D, tex);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, pieces * 2 + 2);
  glDepthMask(GL_TRUE);
}

void Scene::pass(GLuint prog, GLuint fbo, int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glViewport(0, 0, w, h);
  if (prog) glUseProgram(prog);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Scene::end() {
  Target& t = *t_;
  glDisable(GL_BLEND), glDisable(GL_DEPTH_TEST);
  if (t.samples) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t.msFbo), glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.fbo);
    glBlitFramebuffer(0, 0, t.w, t.h, 0, 0, t.w, t.h, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
  }
  auto bind = [](GLenum unit, GLuint t) { glActiveTexture(unit), glBindTexture(GL_TEXTURE_2D, t); };
  int hw = (t.w + 1) / 2, hh = (t.h + 1) / 2;
  if (!simple) {
    bind(GL_TEXTURE0, t.depth), pass(ao_, t.halfFbo[0], hw, hh);
    glUseProgram(blur_);
    glUniform2f(uBlurStep_, 1.f / float(hw), 0), bind(GL_TEXTURE0, t.half[0]), pass(0, t.halfFbo[1], hw, hh);
    glUniform2f(uBlurStep_, 0, 1.f / float(hh)), bind(GL_TEXTURE0, t.half[1]), pass(0, t.halfFbo[0], hw, hh);
    // Reflections, for the next frame to use
    bind(GL_TEXTURE8, t.color), glGenerateMipmap(GL_TEXTURE_2D), bind(GL_TEXTURE0, t.depth), pass(mirror_, t.mirFbo[0], hw, hh);
    glUseProgram(soft_), bind(GL_TEXTURE7, t.half[0]);
    glUniform2f(uSoftStep_, 1.f / float(hw), 0), bind(GL_TEXTURE0, t.mir[0]), pass(0, t.mirFbo[1], hw, hh);
    glUniform2f(uSoftStep_, 0, 1.f / float(hh)), bind(GL_TEXTURE0, t.mir[1]), pass(0, t.mirFbo[0], hw, hh);
    std::copy(f_.vp, f_.vp + 16, t.was);
  }
  auto gw = [&](int i) { return std::max(1, t.w >> (i + 1)); };
  auto gh = [&](int i) { return std::max(1, t.h >> (i + 1)); };
  glUseProgram(down_);
  for (int i = 0; i < kGlowLevels; ++i) glUniform1i(uDown_[0], i == 0), bind(GL_TEXTURE0, i ? t.glow[i - 1] : t.color), pass(0, t.glowFbo[i], gw(i), gh(i));
  glUseProgram(up_), glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE);
  for (int i = kGlowLevels - 1; i > 0; --i) glUniform1f(uUp_, .85f), bind(GL_TEXTURE0, t.glow[i]), pass(0, t.glowFbo[i - 1], gw(i - 1), gh(i - 1));
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE0);
}

void Scene::show(bool wide, int x, int y, int pw, int ph, int w, int h, const float whole[4]) {
  Target& t = targets_[wide];
  glDisable(GL_BLEND), glDisable(GL_DEPTH_TEST);
  glBindVertexArray(empty_);
  auto bind = [](GLenum unit, GLuint tex) { glActiveTexture(unit), glBindTexture(GL_TEXTURE_2D, tex); };
  bind(GL_TEXTURE7, t.half[0]), bind(GL_TEXTURE1, t.glow[0]), bind(GL_TEXTURE0, t.color);
  glUseProgram(post_);
  glUniform4f(uPart_, float(x) / float(t.w), float(y) / float(t.h), float(pw) / float(t.w), float(ph) / float(t.h));
  glUniform4fv(uWhole_, 1, whole);
  pass(0, 0, w, h);
  glActiveTexture(GL_TEXTURE0);
}

}  // namespace cabin
