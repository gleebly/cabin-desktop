#include "compositor.h"

#include <epoxy/egl.h>
#include <epoxy/gl.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-server.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "idle-inhibit-unstable-v1-server.h"
#include "linux-dmabuf-v1-server.h"
#include "pointer-constraints-unstable-v1-server.h"
#include "primary-selection-unstable-v1-server.h"
#include "relative-pointer-unstable-v1-server.h"
#include "viewporter-server.h"
#include "xdg-decoration-unstable-v1-server.h"
#include "xdg-shell-server.h"
#include "xwayland-shell-v1-server.h"
#include "xwm.h"

#ifndef EGL_DRM_RENDER_NODE_FILE_EXT
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#endif

namespace cabin {
namespace {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
  return uint32_t(a) | uint32_t(b) << 8 | uint32_t(c) << 16 | uint32_t(d) << 24;
}
constexpr uint32_t kXRGB = fourcc('X', 'R', '2', '4'), kARGB = fourcc('A', 'R', '2', '4');
constexpr uint32_t kXBGR = fourcc('X', 'B', '2', '4'), kABGR = fourcc('A', 'B', '2', '4');
constexpr uint64_t kModInvalid = 0x00ffffffffffffffULL;

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  bool has(double px, double py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

struct Region {
  std::vector<std::pair<Rect, bool>> ops;
  bool has(double x, double y) const {
    for (auto it = ops.rbegin(); it != ops.rend(); ++it)
      if (it->first.has(x, y)) return it->second;
    return false;
  }
};

struct DmaBuf {
  EGLDisplay dpy = EGL_NO_DISPLAY;
  EGLImageKHR image = EGL_NO_IMAGE_KHR;
  GLuint tex = 0;
  int w = 0, h = 0;
  bool alpha = false, yInvert = false;
  ~DmaBuf() {
    if (tex) glDeleteTextures(1, &tex);
    if (image != EGL_NO_IMAGE_KHR) eglDestroyImageKHR(dpy, image);
  }
};

// A wl_buffer we must not outlive: clears itself when the client destroys it.
struct BufferHold {
  struct Node {
    wl_listener l{};  // first member, so the listener pointer is the Node pointer
    BufferHold* self = nullptr;
  } node;
  wl_resource* res = nullptr;
  BufferHold() {
    node.self = this;
    wl_list_init(&node.l.link);
    node.l.notify = [](wl_listener* l, void*) {
      auto* s = reinterpret_cast<Node*>(l)->self;
      s->set(nullptr);
    };
  }
  ~BufferHold() { set(nullptr); }
  BufferHold(const BufferHold&) = delete;
  BufferHold& operator=(const BufferHold&) = delete;
  void set(wl_resource* r) {
    wl_list_remove(&node.l.link);
    wl_list_init(&node.l.link);
    res = r;
    if (r) wl_resource_add_destroy_listener(r, &node.l);
  }
  void release() {
    if (res) wl_buffer_send_release(res);
    set(nullptr);
  }
};

struct Viewport {
  double sx = -1, sy = -1, sw = -1, sh = -1;
  int dw = -1, dh = -1;
};

struct SurfaceState {
  bool attached = false;
  BufferHold buffer;
  std::shared_ptr<DmaBuf> dmabuf;
  int scale = 1;
  Viewport vp;
  bool inputSet = false, inputInfinite = true;
  Region input;
  bool fullDamage = false;
  Rect damage;  // buffer coordinates
  wl_list frames;
  SurfaceState() { wl_list_init(&frames); }
  ~SurfaceState() {
    wl_resource *r, *tmp;
    wl_resource_for_each_safe(r, tmp, &frames) {
      wl_list_remove(wl_resource_get_link(r));
      wl_list_init(wl_resource_get_link(r));
    }
  }
  void addDamage(Rect r) {
    if (r.w <= 0 || r.h <= 0) return;
    if (damage.w <= 0) { damage = r; return; }
    int64_t x2 = std::max(int64_t(damage.x) + damage.w, int64_t(r.x) + r.w);
    int64_t y2 = std::max(int64_t(damage.y) + damage.h, int64_t(r.y) + r.h);
    damage.x = std::min(damage.x, r.x);
    damage.y = std::min(damage.y, r.y);
    damage.w = int(std::min<int64_t>(x2 - damage.x, INT32_MAX));
    damage.h = int(std::min<int64_t>(y2 - damage.y, INT32_MAX));
  }
};

struct XdgSurface;

struct Surface {
  Compositor* owner = nullptr;
  wl_resource* res = nullptr;
  SurfaceState pending, cached;
  bool hasCached = false;

  // Current state
  BufferHold held;  // dmabuf being sampled; released when replaced
  std::shared_ptr<DmaBuf> dmabuf;
  GLuint shmTex = 0;
  int texW = 0, texH = 0;
  bool hasContent = false, alpha = true;
  int scale = 1;
  Viewport vp;
  bool inputInfinite = true;
  Region input;
  wl_list frames;

  // Subsurface role
  wl_resource* subRes = nullptr;
  Surface* parent = nullptr;
  bool sync = true;
  int x = 0, y = 0, pendX = 0, pendY = 0;
  std::vector<Surface*> stack{nullptr};  // bottom to top; nullptr is this surface

  wl_resource* vpRes = nullptr;
  XdgSurface* xdg = nullptr;

  // Xwayland names the X11 window behind a surface by a serial, set on commit
  wl_resource* xwlRes = nullptr;
  uint64_t xSerial = 0, xPendSerial = 0;

  std::vector<uint32_t> cursorPx;  // premultiplied copy of small surfaces, for use as a cursor

  Surface() { wl_list_init(&frames); }
  int width() const { return vp.dw > 0 ? vp.dw : vp.sw > 0 ? int(vp.sw) : texW / scale; }
  int height() const { return vp.dh > 0 ? vp.dh : vp.sh > 0 ? int(vp.sh) : texH / scale; }
  bool effectiveSync() const {
    for (auto* s = this; s && s->parent; s = s->parent)
      if (s->sync) return true;
    return false;
  }
};

struct Positioner {
  int w = 0, h = 0;
  Rect anchor;
  uint32_t anchorEdge = 0, gravity = 0, adjust = 0;
  int ox = 0, oy = 0;
};

struct XdgSurface {
  Compositor* owner = nullptr;
  wl_resource* res = nullptr;
  Surface* surface = nullptr;
  Rect geom, pendGeom;
  bool geomPending = false, hasGeom = false;
  bool configured = false, mapped = false;

  wl_resource* top = nullptr;
  WindowId id = 0;
  XdgSurface* parent = nullptr;  // dialog's or popup's parent
  std::string title, appId;
  bool fullscreen = false;
  uint64_t commits = 0;

  uint32_t xwin = 0;  // X11 window; then res, top and popup stay null
  bool xMenu = false;  // override-redirect: placed by the app, never focused

  bool isTop() const { return top || (xwin && !xMenu); }

  wl_resource* popup = nullptr;
  Positioner pos;
  Rect popupRect;  // relative to parent geometry
  bool grab = false;

  Rect geometry() const {
    if (hasGeom) return geom;
    return surface ? Rect{0, 0, surface->width(), surface->height()} : Rect{};
  }
};

struct DataSource {
  wl_resource* res = nullptr;  // null: the X11 clipboard
  std::vector<std::string> mimes;
  Compositor* owner = nullptr;
  uint32_t actions = 0;  // drag and drop: copy, move, ask
};

struct Offer {
  Compositor* owner;
  wl_resource* res;
  DataSource* src;  // null once it is gone or may no longer be read
  bool dnd;
  bool accepted = false, dropped = false;
  uint32_t action = 0;
};

struct Drag {
  bool active = false;
  wl_client* client = nullptr;
  DataSource* src = nullptr;  // null: the app moves something within itself
  Surface* icon = nullptr;
  Surface* target = nullptr;
};

struct RelPointer {
  Compositor* owner;
  wl_resource* res;
  wl_resource* pointer;  // the wl_pointer it extends; null once that is gone
};

struct Constraint {
  Compositor* owner;
  wl_resource* res;
  Surface* s;
  bool lock, persistent;
  bool dead = false;  // a oneshot constraint that has ended
};

struct WindowTarget {
  GLuint tex = 0, fbo = 0;
  bool dirty = true;
};

struct Placed {
  Surface* s;
  int x, y;
};

struct DmaParams {
  struct Plane { int fd = -1; uint32_t offset = 0, stride = 0; uint64_t mod = kModInvalid; } planes[4];
  bool used = false;
  ~DmaParams() { for (auto& p : planes) if (p.fd >= 0) ::close(p.fd); }
};

struct FormatMod { uint32_t format, pad; uint64_t mod; };

template <class T> T* ud(wl_resource* r) { return static_cast<T*>(wl_resource_get_user_data(r)); }
void destroyReq(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

// Creates a resource or reports OOM to the client.
wl_resource* make(wl_client* c, const wl_interface* i, int v, uint32_t id) {
  wl_resource* r = wl_resource_create(c, i, v, id);
  if (!r) wl_client_post_no_memory(c);
  return r;
}

// Appends to an array, if there is memory for it.
template <class T> void push(wl_array* a, T v) {
  if (void* p = wl_array_add(a, sizeof v)) memcpy(p, &v, sizeof v);
}

int memfd(const char* name, const void* data, size_t n) {  // read-only for whoever gets it; -1 on failure
  int fd = memfd_create(name, MFD_CLOEXEC | MFD_ALLOW_SEALING);
  for (size_t at = 0; fd >= 0 && at < n;) {
    ssize_t k = write(fd, static_cast<const char*>(data) + at, n - at);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) { ::close(fd); return -1; }
    at += size_t(k);
  }
  if (fd >= 0) fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE);
  return fd;
}

template <class T> void drop(std::vector<T>& v, const T& x) { v.erase(std::remove(v.begin(), v.end(), x), v.end()); }

GLuint compile(GLenum type, const char* src) {
  GLuint s = glCreateShader(type);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[1024];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    std::fprintf(stderr, "cabin: compositor shader: %s\n", log);
  }
  return s;
}

const char* kVS = R"(#version 300 es
uniform vec4 dst; uniform vec4 src; out vec2 uv;
void main(){ vec2 p=vec2(gl_VertexID&1,(gl_VertexID>>1)&1);
 uv=src.xy+p*src.zw; gl_Position=vec4((dst.xy+p*dst.zw)*2.0-1.0,0,1);} )";
const char* kFS = R"(#version 300 es
precision mediump float; in vec2 uv; uniform sampler2D tex; uniform float opaque; out vec4 o;
void main(){ o=texture(tex,uv); o.a=max(o.a,opaque);} )";

}  // namespace

struct Compositor::Impl {
  Compositor* self = nullptr;
  CompositorEvents ev;
  wl_display* dpy = nullptr;
  std::string socket;
  int W = 0, H = 0, refresh = 60000;

  EGLDisplay egl = EGL_NO_DISPLAY;
  bool dmabufOk = false;
  std::vector<FormatMod> formats;
  int formatFd = -1;
  dev_t device = 0;

  GLuint prog = 0, vao = 0;
  GLint uDst = -1, uSrc = -1, uOpaque = -1;

  std::vector<XdgSurface*> xdgs;  // creation order, which is also stacking order
  std::map<WindowId, WindowTarget> targets;
  WindowId nextId = 1;

  std::vector<wl_resource*> pointers, keyboards, dataDevices;
  WindowId focusWin = 0;  // has the keyboard
  WindowId ptrWin = 0;    // has the pointer
  Surface* kbFocus = nullptr;
  Surface* ptrFocus = nullptr;
  double ptrX = 0, ptrY = 0;          // window pixels
  double focusOffX = 0, focusOffY = 0;  // ptrFocus origin
  std::set<uint32_t> buttons, keys;
  xkb_context* xkbCtx = nullptr;
  xkb_keymap* keymap = nullptr;
  xkb_state* xkb = nullptr;
  std::string keymapText;  // the host's, if known
  int keymapFd = -1;
  size_t keymapSize = 0;
  DataSource* selection = nullptr;
  DataSource xSelection;
  std::vector<Offer*> offers;
  Drag drag;
  DataSource* primary = nullptr;
  std::vector<wl_resource*> primDevices;
  std::map<wl_resource*, Surface*> inhibitors;

  Xwm xwm;
  bool xOk = false;
  wl_client* xclient = nullptr;
  wl_global* xshell = nullptr;
  std::map<uint64_t, Surface*> xSurfaces;   // waiting for their X11 window
  std::map<uint64_t, uint32_t> xSerials;    // waiting for their surface

  std::vector<Constraint*> constraints;
  Constraint* active = nullptr;
  std::vector<RelPointer*> relPointers;
  bool hintSet = false;
  double hintX = 0, hintY = 0;
  Surface* preferred = nullptr;  // clicked window of a multi-window app

  Surface* cursorSurface = nullptr;
  Cursor cursor;

  uint32_t serial() { return wl_display_next_serial(dpy); }
  static Impl* of(Compositor* c) { return c->p.get(); }

  // ---- lookup -------------------------------------------------------------
  XdgSurface* byId(WindowId id) const {
    if (id) for (auto* x : xdgs) if (x->id == id) return x;
    return nullptr;
  }
  static XdgSurface* root(XdgSurface* x) {
    for (int guard = 0; x && x->parent && guard < 64; ++guard) x = x->parent;
    return x;
  }
  static XdgSurface* xdgOf(Surface* s) {
    while (s && s->parent) s = s->parent;
    return s ? s->xdg : nullptr;
  }
  void dirty(Surface* s) {
    touch(root(xdgOf(s)));
  }
  void touch(XdgSurface* x) {  // without a role yet it has no id, and nothing to draw
    if (x && x->id) targets[x->id].dirty = true;
  }

  static constexpr int kDeep = 64;  // no app nests windows further; one that does must not exhaust our stack
  static void placeTree(Surface* s, int x, int y, std::vector<Placed>& out, int depth = 0) {
    if (!s->hasContent || depth > kDeep) return;
    for (Surface* c : s->stack) {
      if (!c) out.push_back({s, x, y});
      else placeTree(c, x + c->x, y + c->y, out, depth + 1);
    }
  }
  // gx, gy: where this surface's window geometry origin lands on the TV.
  void placeXdg(XdgSurface* x, int gx, int gy, std::vector<Placed>& out, int depth = 0) {
    if (!x->mapped || !x->surface || depth > kDeep) return;
    if (auto* w = x->xwin ? xwm.find(x->xwin) : nullptr) gx = w->x, gy = w->y;  // X11 positions are absolute
    Rect g = x->geometry();
    placeTree(x->surface, gx - g.x, gy - g.y, out);
    for (auto* c : xdgs)
      if (c->parent == x && c->popup) placeXdg(c, gx + c->popupRect.x, gy + c->popupRect.y, out, depth + 1);
    for (auto* c : xdgs)
      if (c->parent == x && c->isTop()) {
        Rect cg = c->geometry();
        placeXdg(c, std::max(0, (W - cg.w) / 2), std::max(0, (H - cg.h) / 2), out, depth + 1);  // as in origin()
      }
    for (auto* c : xdgs)
      if (c->parent == x && c->xMenu) placeXdg(c, 0, 0, out, depth + 1);
  }
  std::vector<Placed> layout(WindowId id) {
    std::vector<Placed> out;
    if (auto* x = byId(id)) {
      Rect g = x->geometry();
      placeXdg(x, std::max(0, (W - g.w) / 2), std::max(0, (H - g.h) / 2), out);
    }
    return out;
  }
  // Where an xdg surface's geometry origin currently is on the TV.
  void origin(XdgSurface* x, int& ox, int& oy, int depth = 0) {
    if (x->popup && x->parent && depth <= kDeep) {
      origin(x->parent, ox, oy, depth + 1);
      ox += x->popupRect.x;
      oy += x->popupRect.y;
    } else {
      Rect g = x->geometry();
      ox = std::max(0, (W - g.w) / 2);
      oy = std::max(0, (H - g.h) / 2);
    }
  }

  // ---- surface commits ----------------------------------------------------
  static void merge(SurfaceState& from, SurfaceState& to) {
    if (from.attached) {
      if (to.attached && to.buffer.res && to.buffer.res != from.buffer.res) to.buffer.release();
      to.attached = true;
      to.buffer.set(from.buffer.res);
      to.dmabuf = from.dmabuf;
      from.attached = false;
      from.buffer.set(nullptr);
      from.dmabuf.reset();
    }
    to.scale = from.scale;
    to.vp = from.vp;
    if (from.inputSet) {
      to.inputSet = true;
      to.inputInfinite = from.inputInfinite;
      to.input = from.input;
      from.inputSet = false;
    }
    to.fullDamage |= from.fullDamage;
    to.addDamage(from.damage);
    from.fullDamage = false;
    from.damage = {};
    wl_list_insert_list(to.frames.prev, &from.frames);
    wl_list_init(&from.frames);
  }

  void uploadShm(Surface* s, SurfaceState& st, wl_shm_buffer* b) {
    int w = wl_shm_buffer_get_width(b), h = wl_shm_buffer_get_height(b);
    int stride = wl_shm_buffer_get_stride(b);
    uint32_t fmt = wl_shm_buffer_get_format(b);
    bool fresh = !s->shmTex || s->texW != w || s->texH != h || s->dmabuf;
    if (!s->shmTex) {
      glGenTextures(1, &s->shmTex);
      glBindTexture(GL_TEXTURE_2D, s->shmTex);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, s->shmTex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / 4);
    wl_shm_buffer_begin_access(b);  // guards against the client truncating its pool
    auto* px = static_cast<const uint8_t*>(wl_shm_buffer_get_data(b));
    if (fresh) {
      glTexImage2D(GL_TEXTURE_2D, 0, GL_BGRA_EXT, w, h, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, px);
    } else {
      Rect d{0, 0, w, h};
      if (!st.fullDamage) {
        int64_t x2 = std::min<int64_t>(w, int64_t(st.damage.x) + st.damage.w);
        int64_t y2 = std::min<int64_t>(h, int64_t(st.damage.y) + st.damage.h);
        d.x = std::clamp(st.damage.x, 0, w);
        d.y = std::clamp(st.damage.y, 0, h);
        d.w = int(std::max<int64_t>(0, x2 - d.x));
        d.h = int(std::max<int64_t>(0, y2 - d.y));
      }
      if (d.w && d.h)
        glTexSubImage2D(GL_TEXTURE_2D, 0, d.x, d.y, d.w, d.h, GL_BGRA_EXT, GL_UNSIGNED_BYTE,
                        px + size_t(d.y) * stride + size_t(d.x) * 4);
    }
    s->cursorPx.clear();
    if (!s->xdg && !s->parent && w <= 256 && h <= 256)
      for (int y = 0; y < h; ++y) {
        auto* row = reinterpret_cast<const uint32_t*>(px + size_t(y) * size_t(stride));
        s->cursorPx.insert(s->cursorPx.end(), row, row + w);
      }
    wl_shm_buffer_end_access(b);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    s->texW = w;
    s->texH = h;
    s->alpha = fmt == WL_SHM_FORMAT_ARGB8888;
  }

  void apply(Surface* s, SurfaceState& st) {
    if (st.attached) {
      if (s->held.res && s->held.res != st.buffer.res) s->held.release();
      if (!st.buffer.res && !st.dmabuf) {
        s->held.set(nullptr);
        s->dmabuf.reset();
        s->hasContent = false;
        s->cursorPx.clear();
        if (s == cursorSurface) setCursor(Cursor::Hidden);  // taking the picture away is how to hide it
      } else if (st.dmabuf) {
        s->cursorPx.clear();
        s->dmabuf = st.dmabuf;
        s->held.set(st.buffer.res);
        s->texW = st.dmabuf->w;
        s->texH = st.dmabuf->h;
        s->alpha = st.dmabuf->alpha;
        s->hasContent = true;
      } else if (wl_shm_buffer* b = wl_shm_buffer_get(st.buffer.res)) {
        uploadShm(s, st, b);
        s->dmabuf.reset();
        s->hasContent = true;
        wl_buffer_send_release(st.buffer.res);  // copied, so the client can reuse it now
      }
      st.attached = false;
      st.buffer.set(nullptr);
      st.dmabuf.reset();
    }
    s->scale = std::max(1, st.scale);
    s->vp = st.vp;
    if (st.inputSet) {
      s->inputInfinite = st.inputInfinite;
      s->input = st.input;
      st.inputSet = false;
    }
    st.fullDamage = false;
    st.damage = {};
    wl_list_insert_list(s->frames.prev, &st.frames);
    wl_list_init(&st.frames);

    auto kids = s->stack;
    for (Surface* c : kids) {
      if (!c) continue;
      c->x = c->pendX;
      c->y = c->pendY;
      if (c->hasCached && c->effectiveSync()) {
        c->hasCached = false;
        apply(c, c->cached);
      }
    }
    dirty(s);
    if (s == cursorSurface) updateCursor();
  }

  void updateCursor() {
    Surface* s = cursorSurface;
    if (!s || !s->hasContent) return;  // keep the previous one until there is an image
    if (s->cursorPx.empty() && s->dmabuf) readPixels(s);
    if (s->cursorPx.empty()) { setCursor(Cursor::Default); return; }  // too large to be one, or unreadable
    cursor.kind = Cursor::Image;
    cursor.w = s->texW, cursor.h = s->texH;
    cursor.argb = s->cursorPx;
    ++cursor.serial;
  }
  // A cursor drawn on the GPU: the host wants it as pixels.
  static void readPixels(Surface* s) {
    const int w = s->texW, h = s->texH;
    if (w < 1 || h < 1 || w > 256 || h > 256) return;
    GLuint fbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->dmabuf->tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
      std::vector<uint8_t> px(size_t(w) * size_t(h) * 4);
      glPixelStorei(GL_PACK_ALIGNMENT, 4);
      glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
      s->cursorPx.resize(size_t(w) * size_t(h));
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          const uint8_t* q = &px[(size_t(s->dmabuf->yInvert ? h - 1 - y : y) * size_t(w) + size_t(x)) * 4];
          s->cursorPx[size_t(y) * size_t(w) + size_t(x)] = uint32_t(s->alpha ? q[3] : 255) << 24 | uint32_t(q[0]) << 16 | uint32_t(q[1]) << 8 | q[2];
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
  }
  void setCursor(Cursor::Kind k) {
    if (cursor.kind == k && k != Cursor::Image) return;
    cursor.kind = k;
    ++cursor.serial;
  }

  void commit(Surface* s) {
    if (s->xPendSerial) {
      s->xSerial = s->xPendSerial;
      s->xPendSerial = 0;
      xSurfaces[s->xSerial] = s;
      associate(s->xSerial);
    }
    if (s->parent && s->effectiveSync()) {
      merge(s->pending, s->cached);
      s->hasCached = true;
      return;
    }
    if (s->hasCached) {
      merge(s->pending, s->cached);
      s->hasCached = false;
      apply(s, s->cached);
    } else {
      apply(s, s->pending);
    }
    if (s->xdg) commitXdg(s->xdg);
  }

  void commitXdg(XdgSurface* x) {
    if (x->geomPending) {
      x->geom = x->pendGeom;
      x->hasGeom = true;
      x->geomPending = false;
    }
    if (!x->top && !x->popup && !x->xwin) return;
    ++x->commits;
    bool content = x->surface->hasContent;
    if (!x->configured && !content && !x->xwin) {
      configure(x);
      return;
    }
    if (content && !x->mapped) {
      x->mapped = true;
      dirty(x->surface);
      if (x->isTop()) preferred = nullptr;  // a new window or dialog takes the keyboard
      announceWindow(x);
      refocus();
    } else if (!content && x->mapped) {
      unmap(x);
      x->configured = false;
    }
  }

  void announceWindow(XdgSurface* x) {
    if (!x->isTop() || x->parent || !x->mapped || !ev.mapped) return;
    pid_t pid = 0;
    if (x->xwin) {
      if (auto* w = xwm.find(x->xwin)) pid = w->pid;
    } else {
      wl_client_get_credentials(wl_resource_get_client(x->res), &pid, nullptr, nullptr);
    }
    touch(x);
    ev.mapped(x->id, pid);
  }

  // ---- X11 windows --------------------------------------------------------
  XdgSurface* byXwin(uint32_t w) const {
    if (w) for (auto* x : xdgs) if (x->xwin == w) return x;
    return nullptr;
  }

  void associate(uint64_t serial) {
    auto s = xSurfaces.find(serial);
    auto w = xSerials.find(serial);
    if (s == xSurfaces.end() || w == xSerials.end()) return;
    Surface* surf = s->second;
    uint32_t win = w->second;
    xSurfaces.erase(s);
    xSerials.erase(w);
    const XWin* xw = xwm.find(win);
    if (!xw || surf->xdg) return;
    if (auto* old = byXwin(win)) destroyX(old);
    auto* x = new XdgSurface;
    x->owner = self;
    x->surface = surf;
    x->xwin = win;
    x->xMenu = xw->overrideRedirect;
    x->parent = xParent(*xw);
    // A menu with no owner would be invisible; big ones are splash screens or old games.
    if (x->xMenu && !x->parent && xw->w >= 200 && xw->h >= 150) x->xMenu = false;
    x->id = nextId++;
    surf->xdg = x;
    surf->cursorPx.clear();
    xdgs.push_back(x);
    if (surf->hasContent) commitXdg(x);
  }
  XdgSurface* xParent(const XWin& w) {
    if (auto* t = byXwin(w.transientFor)) return w.overrideRedirect ? root(t) : t;
    if (!w.overrideRedirect) return nullptr;
    // Menus rarely say whose they are: the focused window, else the app's newest.
    auto* f = byId(focusWin);
    if (f && f->xwin && xwm.sameClient(f->xwin, w.win)) return f;
    for (auto it = xdgs.rbegin(); it != xdgs.rend(); ++it)
      if ((*it)->xwin && !(*it)->xMenu && (*it)->mapped && xwm.sameClient((*it)->xwin, w.win)) return root(*it);
    return f && f->xwin ? f : nullptr;
  }
  // Windows outlive their parent as windows in their own right.
  void orphan(XdgSurface* x) {
    auto all = xdgs;
    for (auto* c : all)
      if (c->parent == x) {
        c->parent = c->isTop() ? x->parent : nullptr;
        if (c->popup) unmap(c);
        else if (!c->parent) announceWindow(c);
      }
  }
  void destroyX(XdgSurface* x) {
    unmap(x);
    orphan(x);
    dropTarget(x->id);
    if (x->surface) x->surface->xdg = nullptr;
    drop(xdgs, x);
    delete x;
  }
  void xChanged(uint32_t win) {
    auto* x = byXwin(win);
    if (x && x->surface) dirty(x->surface);
  }
  void xStopped() {
    xclient = nullptr;
    xSurfaces.clear();
    xSerials.clear();
    for (auto all = xdgs; auto* x : all) if (x->xwin && std::find(xdgs.begin(), xdgs.end(), x) != xdgs.end()) destroyX(x);
    if (selection == &xSelection) setSelection(nullptr);
  }

  void unmap(XdgSurface* x) {
    if (!x->mapped) return;
    touch(root(x));
    x->mapped = false;
    if (x->surface && ptrFocus && xdgOf(ptrFocus) == x) setPointerFocus(nullptr, 0, 0);
    if (preferred && preferred == x->surface) preferred = nullptr;
    if (x->isTop() && !x->parent) {
      WindowId id = x->id;
      dropTarget(id);
      if (focusWin == id) focusWin = 0;
      if (ptrWin == id) ptrWin = 0;
      if (ev.unmapped) ev.unmapped(id);
    }
    refocus();
  }
  void dropTarget(WindowId id) {
    auto it = targets.find(id);
    if (it == targets.end()) return;
    if (it->second.fbo) glDeleteFramebuffers(1, &it->second.fbo);
    if (it->second.tex) glDeleteTextures(1, &it->second.tex);
    targets.erase(it);
  }

  void configure(XdgSurface* x) {
    if (x->top) {
      wl_array st;
      wl_array_init(&st);
      auto add = [&](uint32_t v) { push(&st, v); };
      bool big = !x->parent;
      if (big) add(XDG_TOPLEVEL_STATE_MAXIMIZED);
      if (x->fullscreen) add(XDG_TOPLEVEL_STATE_FULLSCREEN);
      if (focusWin && root(x)->id == focusWin) add(XDG_TOPLEVEL_STATE_ACTIVATED);
      xdg_toplevel_send_configure(x->top, big || x->fullscreen ? W : 0, big || x->fullscreen ? H : 0, &st);
      wl_array_release(&st);
    } else if (x->popup) {
      xdg_popup_send_configure(x->popup, x->popupRect.x, x->popupRect.y, x->popupRect.w, x->popupRect.h);
    } else {
      return;
    }
    x->configured = true;
    xdg_surface_send_configure(x->res, serial());
  }

  // Places a popup per its positioner, flipping then sliding to stay on the TV.
  void placePopup(XdgSurface* x) {
    const Positioner& p = x->pos;
    int px = 0, py = 0;
    if (x->parent) origin(x->parent, px, py);
    auto left = [](uint32_t e) { return e == 3 || e == 5 || e == 6; };   // left, top_left, bottom_left
    auto right = [](uint32_t e) { return e == 4 || e == 7 || e == 8; };  // right, top_right, bottom_right
    auto top = [](uint32_t e) { return e == 1 || e == 5 || e == 7; };
    auto bottom = [](uint32_t e) { return e == 2 || e == 6 || e == 8; };
    // sign -1/0/+1 for anchor edge and gravity along one axis
    auto solve = [](int a0, int alen, int as, int gs, int off, int len) {
      int a = as < 0 ? a0 : as > 0 ? a0 + alen : a0 + alen / 2;
      return (gs < 0 ? a - len : gs > 0 ? a : a - len / 2) + off;
    };
    auto axis = [&](int a0, int alen, int as, int gs, int off, int len, int org, int limit, bool flip, bool slide) {
      int v = solve(a0, alen, as, gs, off, len);
      auto fits = [&](int c) { return org + c >= 0 && org + c + len <= limit; };
      if (!fits(v) && flip) {
        int f = solve(a0, alen, -as, -gs, -off, len);
        if (fits(f)) v = f;
      }
      if (!fits(v) && slide) v = std::max(0, std::min(org + v, limit - len)) - org;
      return v;
    };
    int ax = left(p.anchorEdge) ? -1 : right(p.anchorEdge) ? 1 : 0, gx = left(p.gravity) ? -1 : right(p.gravity) ? 1 : 0;
    int ay = top(p.anchorEdge) ? -1 : bottom(p.anchorEdge) ? 1 : 0, gy = top(p.gravity) ? -1 : bottom(p.gravity) ? 1 : 0;
    x->popupRect = {axis(p.anchor.x, p.anchor.w, ax, gx, p.ox, p.w, px, W, p.adjust & 4, p.adjust & 1),
                    axis(p.anchor.y, p.anchor.h, ay, gy, p.oy, p.h, py, H, p.adjust & 8, p.adjust & 2), p.w, p.h};
  }

  // ---- input --------------------------------------------------------------
  template <class F> void each(std::vector<wl_resource*>& v, Surface* s, F f) {
    if (!s) return;
    wl_client* c = wl_resource_get_client(s->res);
    for (auto* r : v) if (wl_resource_get_client(r) == c) f(r);
  }
  static void pframe(wl_resource* r) {
    if (wl_resource_get_version(r) >= 5) wl_pointer_send_frame(r);
  }

  XdgSurface* topGrab() {
    for (auto it = xdgs.rbegin(); it != xdgs.rend(); ++it)
      if ((*it)->popup && (*it)->grab && (*it)->mapped && focusWin && root(*it)->id == focusWin) return *it;
    return nullptr;
  }

  void closeMenus() {
    for (auto* g = topGrab(); g && g->popup;) {
      auto* next = g->parent;
      xdg_popup_send_popup_done(g->popup);
      g = next;
    }
  }

  // Keyboard goes to the newest grabbing popup, else the newest dialog, else the window.
  void refocus() {
    Surface* want = nullptr;
    if (focusWin) {
      if (auto* g = topGrab()) want = g->surface;
      if (!want && preferred && preferred->xdg && preferred->xdg->mapped && root(preferred->xdg)->id == focusWin) want = preferred;
      for (auto it = xdgs.rbegin(); it != xdgs.rend() && !want; ++it)
        if ((*it)->isTop() && (*it)->mapped && root(*it)->id == focusWin) want = (*it)->surface;
    }
    setKeyboardFocus(want);
    xwm.focus(want && want->xdg ? want->xdg->xwin : 0);
  }
  void sendMods(wl_resource* k) {
    wl_keyboard_send_modifiers(k, serial(), xkb_state_serialize_mods(xkb, XKB_STATE_MODS_DEPRESSED),
                               xkb_state_serialize_mods(xkb, XKB_STATE_MODS_LATCHED),
                               xkb_state_serialize_mods(xkb, XKB_STATE_MODS_LOCKED),
                               xkb_state_serialize_layout(xkb, XKB_STATE_LAYOUT_EFFECTIVE));
  }
  void sendEnter(wl_resource* k, Surface* s) {
    wl_array arr;
    wl_array_init(&arr);
    for (uint32_t key : keys) push(&arr, key);
    wl_keyboard_send_enter(k, serial(), s->res, &arr);
    wl_array_release(&arr);
    sendMods(k);
  }
  void setKeyboardFocus(Surface* s) {
    if (s == kbFocus) return;
    wl_client* oldc = kbFocus ? wl_resource_get_client(kbFocus->res) : nullptr;
    if (kbFocus) each(keyboards, kbFocus, [&](wl_resource* k) { wl_keyboard_send_leave(k, serial(), kbFocus->res); });
    kbFocus = s;
    updateConstraint();  // they need the keyboard as well as the pointer
    if (!s) return;
    if (wl_resource_get_client(s->res) != oldc)
      for (auto* d : dataDevices)
        if (wl_resource_get_client(d) == wl_resource_get_client(s->res)) sendSelection(d);
    if (wl_resource_get_client(s->res) != oldc) each(primDevices, s, [&](wl_resource* d) { sendPrimary(d); });
    each(keyboards, s, [&](wl_resource* k) { sendEnter(k, s); });
  }
  void setPointerFocus(Surface* s, double ox, double oy) {
    focusOffX = ox;
    focusOffY = oy;
    if (s == ptrFocus) return;
    if (ptrFocus)
      each(pointers, ptrFocus, [&](wl_resource* r) {
        wl_pointer_send_leave(r, serial(), ptrFocus->res);
        pframe(r);
      });
    if (!s || !ptrFocus || wl_resource_get_client(s->res) != wl_resource_get_client(ptrFocus->res)) {
      cursorSurface = nullptr;  // the next app picks its own
      setCursor(Cursor::Default);
    }
    ptrFocus = s;
    if (s)
      each(pointers, s, [&](wl_resource* r) {
        wl_pointer_send_enter(r, serial(), s->res, wl_fixed_from_double(ptrX - ox), wl_fixed_from_double(ptrY - oy));
        pframe(r);
      });
    updateConstraint();
  }

  // Games lock the pointer (mouse look) or confine it (strategy games). Either
  // holds only while the pointer is on their surface, so leaving the TV ends it.
  void updateConstraint() {
    Constraint* want = nullptr;
    if (ptrFocus && kbFocus && ptrWin == focusWin)  // not for an app the pointer merely passes over
      for (auto* k : constraints) if (k->s == ptrFocus && !k->dead) want = k;
    if (want == active) return;
    if (auto* old = active) {
      active = nullptr;
      old->dead = !old->persistent;
      if (old->lock) zwp_locked_pointer_v1_send_unlocked(old->res);
      else zwp_confined_pointer_v1_send_unconfined(old->res);
    }
    active = want;
    if (!want) return;
    hintSet = false;
    if (want->lock) zwp_locked_pointer_v1_send_locked(want->res);
    else zwp_confined_pointer_v1_send_confined(want->res);
  }
  Surface* hitTest(double x, double y, int& ox, int& oy) {
    auto list = layout(ptrWin);
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
      double lx = x - it->x, ly = y - it->y;
      if (!Rect{0, 0, it->s->width(), it->s->height()}.has(lx, ly)) continue;
      if (!it->s->inputInfinite && !it->s->input.has(lx, ly)) continue;
      ox = it->x, oy = it->y;
      return it->s;
    }
    return nullptr;
  }
  void motion(double x, double y, uint32_t ms) {
    if (drag.active) {
      ptrX = x, ptrY = y;
      dragMotion(x, y, ms);
      return;
    }
    if (active && active->lock) return;
    if (active) {
      x = std::clamp(x, focusOffX, focusOffX + std::max(0, active->s->width() - 1));
      y = std::clamp(y, focusOffY, focusOffY + std::max(0, active->s->height() - 1));
    }
    ptrX = x;
    ptrY = y;
    if (buttons.empty()) {  // a held button keeps the surface it was pressed on
      int ox = 0, oy = 0;
      Surface* hit = hitTest(x, y, ox, oy);
      bool same = hit == ptrFocus;
      setPointerFocus(hit, ox, oy);
      if (!same) return;  // enter carried the position
    }
    each(pointers, ptrFocus, [&](wl_resource* r) {
      wl_pointer_send_motion(r, ms, wl_fixed_from_double(x - focusOffX), wl_fixed_from_double(y - focusOffY));
      pframe(r);
    });
  }

  wl_resource* makeOffer(wl_resource* dev, DataSource* src, bool dnd);
  // Copied or selected text goes to the app in use only, and an offer kept from earlier
  // does not give access to what was copied since.
  bool mayRead(wl_resource* offer, const Offer* o, const DataSource* current) const {
    return o->src && o->src == current && kbFocus && wl_resource_get_client(kbFocus->res) == wl_resource_get_client(offer);
  }
  void sendSelection(wl_resource* dev);
  void setSelection(DataSource* n);
  void sendPrimary(wl_resource* dev);
  void setPrimary(DataSource* n);
  void dragMotion(double x, double y, uint32_t ms);
  void dragLeave();
  void endDrag(bool dropped);

  // ---- setup --------------------------------------------------------------
  bool initGl(std::string* err);
  bool initKeymap(std::string* err);
  bool loadKeymap(std::string* err);
  std::shared_ptr<DmaBuf> import(DmaParams& p, int w, int h, uint32_t format, uint32_t flags);
  void globals();

  static const struct wl_surface_interface surfaceImpl;
  static const struct wl_compositor_interface compositorImpl;
  static const struct wl_region_interface regionImpl;
  static const struct wl_subcompositor_interface subcompositorImpl;
  static const struct wl_subsurface_interface subsurfaceImpl;
  static const struct xdg_wm_base_interface wmImpl;
  static const struct xdg_positioner_interface positionerImpl;
  static const struct xdg_surface_interface xdgSurfaceImpl;
  static const struct xdg_toplevel_interface toplevelImpl;
  static const struct xdg_popup_interface popupImpl;
  static const struct wl_seat_interface seatImpl;
  static const struct wl_pointer_interface pointerImpl;
  static const struct wl_keyboard_interface keyboardImpl;
  static const struct wl_touch_interface touchImpl;
  static const struct wl_output_interface outputImpl;
  static const struct wl_data_device_manager_interface ddmImpl;
  static const struct wl_data_device_interface dataDeviceImpl;
  static const struct wl_data_source_interface dataSourceImpl;
  static const struct wl_data_offer_interface dataOfferImpl;
  static const struct zwp_linux_dmabuf_v1_interface dmabufImpl;
  static const struct zwp_linux_buffer_params_v1_interface paramsImpl;
  static const struct zwp_linux_dmabuf_feedback_v1_interface feedbackImpl;
  static const struct wl_buffer_interface bufferImpl;
  static const struct wp_viewporter_interface viewporterImpl;
  static const struct wp_viewport_interface viewportImpl;
  static const struct zxdg_decoration_manager_v1_interface decoManagerImpl;
  static const struct zxdg_toplevel_decoration_v1_interface decoImpl;
  static const struct xwayland_shell_v1_interface xshellImpl;
  static const struct xwayland_surface_v1_interface xsurfaceImpl;
  static const struct zwp_pointer_constraints_v1_interface constraintsImpl;
  static const struct zwp_locked_pointer_v1_interface lockedImpl;
  static const struct zwp_confined_pointer_v1_interface confinedImpl;
  static const struct zwp_relative_pointer_manager_v1_interface relManagerImpl;
  static const struct zwp_relative_pointer_v1_interface relPointerImpl;
  static const struct zwp_primary_selection_source_v1_interface primSourceImpl;
  static const struct zwp_primary_selection_offer_v1_interface primOfferImpl;
  static const struct zwp_primary_selection_device_v1_interface primDeviceImpl;
  static const struct zwp_primary_selection_device_manager_v1_interface primManagerImpl;
  static const struct zwp_idle_inhibitor_v1_interface inhibitorImpl;
  static const struct zwp_idle_inhibit_manager_v1_interface inhibitManagerImpl;
  static void constrain(wl_client* c, wl_resource* r, uint32_t id, wl_resource* sr, uint32_t lifetime, bool lock);

  static void surfaceGone(wl_resource* r);
  static void xdgSurfaceGone(wl_resource* r);
  static void sendFeedback(wl_client* c, uint32_t id, int version, Compositor* o);
  static void createBuffer(wl_client* c, wl_resource* r, uint32_t id, int w, int h, uint32_t fmt, uint32_t flags);
  static void viewportGone(wl_resource* r) {
    if (auto* s = ud<Surface>(r)) {
      s->vpRes = nullptr;
      s->pending.vp = {};
    }
  }
  static void unparent(Surface* s) {
    if (s->parent) {
      dropFrom(s);
      of(s->owner)->dirty(s->parent);
    }
    s->parent = nullptr;
  }
  static void dropFrom(Surface* s) { drop(s->parent->stack, s); }
};

using I = Compositor::Impl;

#define OWNER(r) (static_cast<Compositor*>(wl_resource_get_user_data(r)))

// ---- wl_compositor / wl_surface ---------------------------------------------
const struct wl_region_interface I::regionImpl = {
    .destroy = destroyReq,
    .add = [](wl_client*, wl_resource* r, int x, int y, int w, int h) { ud<Region>(r)->ops.push_back({{x, y, w, h}, true}); },
    .subtract = [](wl_client*, wl_resource* r, int x, int y, int w, int h) { ud<Region>(r)->ops.push_back({{x, y, w, h}, false}); },
};

const struct wl_surface_interface I::surfaceImpl = {
    .destroy = destroyReq,
    .attach =
        [](wl_client*, wl_resource* r, wl_resource* buf, int, int) {
          auto* s = ud<Surface>(r);
          s->pending.attached = true;
          s->pending.buffer.set(buf);
          s->pending.dmabuf.reset();
          if (buf && !wl_shm_buffer_get(buf)) s->pending.dmabuf = *ud<std::shared_ptr<DmaBuf>>(buf);
        },
    .damage = [](wl_client*, wl_resource* r, int, int, int, int) { ud<Surface>(r)->pending.fullDamage = true; },
    .frame =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          wl_resource* cb = make(c, &wl_callback_interface, 1, id);
          if (!cb) return;
          wl_resource_set_implementation(cb, nullptr, nullptr, [](wl_resource* x) { wl_list_remove(wl_resource_get_link(x)); });
          wl_list_insert(ud<Surface>(r)->pending.frames.prev, wl_resource_get_link(cb));
        },
    .set_opaque_region = [](wl_client*, wl_resource*, wl_resource*) {},
    .set_input_region =
        [](wl_client*, wl_resource* r, wl_resource* reg) {
          auto& p = ud<Surface>(r)->pending;
          p.inputSet = true;
          p.inputInfinite = !reg;
          p.input = reg ? *ud<Region>(reg) : Region{};
        },
    .commit = [](wl_client*, wl_resource* r) { auto* s = ud<Surface>(r); I::of(s->owner)->commit(s); },
    .set_buffer_transform = [](wl_client*, wl_resource*, int) {},
    .set_buffer_scale =
        [](wl_client*, wl_resource* r, int v) {
          if (v < 1) wl_resource_post_error(r, WL_SURFACE_ERROR_INVALID_SCALE, "scale must be positive");
          else ud<Surface>(r)->pending.scale = v;
        },
    .damage_buffer = [](wl_client*, wl_resource* r, int x, int y, int w, int h) { ud<Surface>(r)->pending.addDamage({x, y, w, h}); },
    .offset = [](wl_client*, wl_resource*, int, int) {},
};

void I::surfaceGone(wl_resource* r) {
  auto* s = ud<Surface>(r);
  I* p = of(s->owner);
  if (p->preferred == s) p->preferred = nullptr;
  if (p->drag.icon == s) p->drag.icon = nullptr;
  if (p->drag.target == s) p->drag.target = nullptr;
  for (auto& [r2, is] : p->inhibitors) if (is == s) is = nullptr;
  if (p->cursorSurface == s) p->cursorSurface = nullptr, p->setCursor(Cursor::Hidden);
  if (p->active && p->active->s == s) p->active = nullptr;
  for (auto* k : p->constraints) if (k->s == s) k->s = nullptr, k->dead = true;
  if (s->xSerial) p->xSurfaces.erase(s->xSerial);
  if (s->xwlRes) wl_resource_set_user_data(s->xwlRes, nullptr);
  if (p->kbFocus == s) p->kbFocus = nullptr;
  if (p->ptrFocus == s) {
    p->ptrFocus = nullptr;
    p->buttons.clear();
  }
  if (s->xdg) {
    auto* x = s->xdg;
    p->unmap(x);
    x->surface = nullptr;
    s->xdg = nullptr;
    if (x->xwin) p->destroyX(x);
  }
  unparent(s);
  for (auto* c : s->stack) if (c) c->parent = nullptr;
  if (s->subRes) wl_resource_set_user_data(s->subRes, nullptr);
  if (s->vpRes) wl_resource_set_user_data(s->vpRes, nullptr);
  s->held.release();
  wl_resource *cb, *tmp;
  wl_resource_for_each_safe(cb, tmp, &s->frames) {
    wl_list_remove(wl_resource_get_link(cb));
    wl_list_init(wl_resource_get_link(cb));
  }
  if (s->shmTex) glDeleteTextures(1, &s->shmTex);
  delete s;
}

const struct wl_compositor_interface I::compositorImpl = {
    .create_surface =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          wl_resource* res = make(c, &wl_surface_interface, wl_resource_get_version(r), id);
          if (!res) return;
          auto* s = new Surface;
          s->owner = OWNER(r);
          s->res = res;
          wl_resource_set_implementation(res, &surfaceImpl, s, surfaceGone);
        },
    .create_region =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          if (wl_resource* res = make(c, &wl_region_interface, wl_resource_get_version(r), id))
            wl_resource_set_implementation(res, &regionImpl, new Region, [](wl_resource* x) { delete ud<Region>(x); });
        },
};

static void restack(wl_resource* r, wl_resource* sibRes, int after) {
  auto* s = ud<Surface>(r);
  if (!s || !s->parent) return;
  auto* sib = ud<Surface>(sibRes);
  auto& st = s->parent->stack;
  Surface* key = sib == s->parent ? nullptr : sib;
  if (sib == s || std::find(st.begin(), st.end(), key) == st.end()) {
    wl_resource_post_error(r, WL_SUBSURFACE_ERROR_BAD_SURFACE, "not a sibling or parent");
    return;
  }
  drop(st, s);
  st.insert(std::find(st.begin(), st.end(), key) + after, s);
}

const struct wl_subsurface_interface I::subsurfaceImpl = {
    .destroy = destroyReq,
    .set_position = [](wl_client*, wl_resource* r, int x, int y) { if (auto* s = ud<Surface>(r)) s->pendX = x, s->pendY = y; },
    .place_above = [](wl_client*, wl_resource* r, wl_resource* o) { restack(r, o, 1); },
    .place_below = [](wl_client*, wl_resource* r, wl_resource* o) { restack(r, o, 0); },
    .set_sync = [](wl_client*, wl_resource* r) { if (auto* s = ud<Surface>(r)) s->sync = true; },
    .set_desync =
        [](wl_client*, wl_resource* r) {
          auto* s = ud<Surface>(r);
          if (!s) return;
          s->sync = false;
          if (s->hasCached && !s->effectiveSync()) {
            s->hasCached = false;
            I::of(s->owner)->apply(s, s->cached);
          }
        },
};

const struct wl_subcompositor_interface I::subcompositorImpl = {
    .destroy = destroyReq,
    .get_subsurface =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* sr, wl_resource* pr) {
          auto *s = ud<Surface>(sr), *par = ud<Surface>(pr);
          bool bad = s->parent || s->subRes || s->xdg;
          for (auto* a = par; a && !bad; a = a->parent) bad = a == s;
          if (bad) {
            wl_resource_post_error(r, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE, "surface already has a role or is an ancestor");
            return;
          }
          wl_resource* res = make(c, &wl_subsurface_interface, wl_resource_get_version(r), id);
          if (!res) return;
          s->subRes = res;
          s->parent = par;
          s->sync = true;
          par->stack.push_back(s);
          wl_resource_set_implementation(res, &subsurfaceImpl, s, [](wl_resource* x) {
            if (auto* q = ud<Surface>(x)) {
              q->subRes = nullptr;
              unparent(q);
            }
          });
        },
};

// ---- xdg-shell ----------------------------------------------------------------
const struct xdg_positioner_interface I::positionerImpl = {
    .destroy = destroyReq,
    .set_size = [](wl_client*, wl_resource* r, int w, int h) { ud<Positioner>(r)->w = w, ud<Positioner>(r)->h = h; },
    .set_anchor_rect = [](wl_client*, wl_resource* r, int x, int y, int w, int h) { ud<Positioner>(r)->anchor = {x, y, w, h}; },
    .set_anchor = [](wl_client*, wl_resource* r, uint32_t v) { ud<Positioner>(r)->anchorEdge = v; },
    .set_gravity = [](wl_client*, wl_resource* r, uint32_t v) { ud<Positioner>(r)->gravity = v; },
    .set_constraint_adjustment = [](wl_client*, wl_resource* r, uint32_t v) { ud<Positioner>(r)->adjust = v; },
    .set_offset = [](wl_client*, wl_resource* r, int x, int y) { ud<Positioner>(r)->ox = x, ud<Positioner>(r)->oy = y; },
    .set_reactive = [](wl_client*, wl_resource*) {},
    .set_parent_size = [](wl_client*, wl_resource*, int, int) {},
    .set_parent_configure = [](wl_client*, wl_resource*, uint32_t) {},
};

static std::string clip(const char* s) { return std::string(s).substr(0, 512); }

const struct xdg_toplevel_interface I::toplevelImpl = {
    .destroy = destroyReq,
    .set_parent =
        [](wl_client*, wl_resource* r, wl_resource* pr) {
          auto* x = ud<XdgSurface>(r);
          auto* np = pr ? ud<XdgSurface>(pr) : nullptr;
          if (!x || x->mapped) return;  // re-parenting a live window would move it between slots
          for (auto* a = np; a; a = a->parent) if (a == x) return;
          x->parent = np;
        },
    .set_title = [](wl_client*, wl_resource* r, const char* t) { if (auto* x = ud<XdgSurface>(r)) x->title = clip(t); },
    .set_app_id = [](wl_client*, wl_resource* r, const char* t) { if (auto* x = ud<XdgSurface>(r)) x->appId = clip(t); },
    .show_window_menu = [](wl_client*, wl_resource*, wl_resource*, uint32_t, int, int) {},
    .move = [](wl_client*, wl_resource*, wl_resource*, uint32_t) {},
    .resize = [](wl_client*, wl_resource*, wl_resource*, uint32_t, uint32_t) {},
    .set_max_size = [](wl_client*, wl_resource*, int, int) {},
    .set_min_size = [](wl_client*, wl_resource*, int, int) {},
    .set_maximized = [](wl_client*, wl_resource* r) { if (auto* x = ud<XdgSurface>(r); x && x->configured) I::of(x->owner)->configure(x); },
    .unset_maximized = [](wl_client*, wl_resource* r) { if (auto* x = ud<XdgSurface>(r); x && x->configured) I::of(x->owner)->configure(x); },
    .set_fullscreen =
        [](wl_client*, wl_resource* r, wl_resource*) {
          if (auto* x = ud<XdgSurface>(r)) { x->fullscreen = true; if (x->configured) I::of(x->owner)->configure(x); }
        },
    .unset_fullscreen =
        [](wl_client*, wl_resource* r) {
          if (auto* x = ud<XdgSurface>(r)) { x->fullscreen = false; if (x->configured) I::of(x->owner)->configure(x); }
        },
    .set_minimized = [](wl_client*, wl_resource*) {},
};

const struct xdg_popup_interface I::popupImpl = {
    .destroy = destroyReq,
    .grab =
        [](wl_client*, wl_resource* r, wl_resource*, uint32_t) {
          if (auto* x = ud<XdgSurface>(r)) { x->grab = true; I::of(x->owner)->refocus(); }
        },
    .reposition =
        [](wl_client*, wl_resource* r, wl_resource* pr, uint32_t token) {
          auto* x = ud<XdgSurface>(r);
          if (!x) return;
          x->pos = *ud<Positioner>(pr);
          I* p = I::of(x->owner);
          p->placePopup(x);
          xdg_popup_send_repositioned(r, token);
          p->configure(x);
          if (x->surface) p->dirty(x->surface);
        },
};

// The toplevel or popup object went away; the xdg_surface may live on.
static void roleGone(wl_resource* r) {
  auto* x = ud<XdgSurface>(r);
  if (!x) return;
  I* p = I::of(x->owner);
  p->unmap(x);
  p->orphan(x);
  if (x->id) p->dropTarget(x->id);
  x->top = x->popup = nullptr;
  x->parent = nullptr;
  x->grab = x->configured = false;
  x->id = 0;
}

const struct xdg_surface_interface I::xdgSurfaceImpl = {
    .destroy = destroyReq,
    .get_toplevel =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          auto* x = ud<XdgSurface>(r);
          if (x->top || x->popup) { wl_resource_post_error(r, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED, "role already set"); return; }
          x->top = make(c, &xdg_toplevel_interface, wl_resource_get_version(r), id);
          if (!x->top) return;
          x->id = I::of(x->owner)->nextId++;
          wl_resource_set_implementation(x->top, &toplevelImpl, x, roleGone);
        },
    .get_popup =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* pr, wl_resource* posr) {
          auto* x = ud<XdgSurface>(r);
          if (x->top || x->popup) { wl_resource_post_error(r, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED, "role already set"); return; }
          bool bad = !pr;
          for (auto* a = pr ? ud<XdgSurface>(pr) : nullptr; a && !bad; a = a->parent) bad = a == x;  // nor may it descend from itself
          if (bad) { wl_resource_post_error(r, XDG_WM_BASE_ERROR_INVALID_POPUP_PARENT, "popup needs a parent"); return; }
          x->popup = make(c, &xdg_popup_interface, wl_resource_get_version(r), id);
          if (!x->popup) return;
          x->parent = ud<XdgSurface>(pr);
          x->pos = *ud<Positioner>(posr);
          I::of(x->owner)->placePopup(x);
          wl_resource_set_implementation(x->popup, &popupImpl, x, roleGone);
        },
    .set_window_geometry =
        [](wl_client*, wl_resource* r, int x, int y, int w, int h) {
          auto* s = ud<XdgSurface>(r);
          if (w > 0 && h > 0) s->pendGeom = {x, y, w, h}, s->geomPending = true;
        },
    .ack_configure = [](wl_client*, wl_resource*, uint32_t) {},
};

void I::xdgSurfaceGone(wl_resource* r) {
  auto* x = ud<XdgSurface>(r);
  I* p = of(x->owner);
  wl_resource* role = x->top ? x->top : x->popup;
  if (role) {  // on client disconnect the role object can be destroyed after us
    roleGone(role);
    wl_resource_set_user_data(role, nullptr);
  }
  for (auto* c : p->xdgs) if (c->parent == x) c->parent = nullptr;
  if (x->surface) x->surface->xdg = nullptr;
  drop(p->xdgs, x);
  delete x;
}

const struct xdg_wm_base_interface I::wmImpl = {
    .destroy = destroyReq,
    .create_positioner =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          if (wl_resource* res = make(c, &xdg_positioner_interface, wl_resource_get_version(r), id))
            wl_resource_set_implementation(res, &positionerImpl, new Positioner, [](wl_resource* x) { delete ud<Positioner>(x); });
        },
    .get_xdg_surface =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* sr) {
          auto* s = ud<Surface>(sr);
          if (s->xdg || s->subRes) { wl_resource_post_error(r, XDG_WM_BASE_ERROR_ROLE, "surface already has a role"); return; }
          wl_resource* res = make(c, &xdg_surface_interface, wl_resource_get_version(r), id);
          if (!res) return;
          auto* x = new XdgSurface;
          x->owner = s->owner;
          x->res = res;
          x->surface = s;
          s->xdg = x;
          I::of(x->owner)->xdgs.push_back(x);
          wl_resource_set_implementation(res, &xdgSurfaceImpl, x, xdgSurfaceGone);
        },
    .pong = [](wl_client*, wl_resource*, uint32_t) {},
};

// ---- seat -----------------------------------------------------------------------
const struct wl_pointer_interface I::pointerImpl = {
    .set_cursor =
        [](wl_client* c, wl_resource* r, uint32_t, wl_resource* sr, int hx, int hy) {
          I* p = I::of(OWNER(r));
          if (!p->ptrFocus || wl_resource_get_client(p->ptrFocus->res) != c) return;
          p->cursorSurface = sr ? ud<Surface>(sr) : nullptr;
          p->cursor.hotX = hx, p->cursor.hotY = hy;
          if (sr) p->updateCursor();
          else p->setCursor(Cursor::Hidden);
        },
    .release = destroyReq,
};
const struct wl_keyboard_interface I::keyboardImpl = {.release = destroyReq};
const struct wl_touch_interface I::touchImpl = {.release = destroyReq};

const struct wl_seat_interface I::seatImpl = {
    .get_pointer =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          wl_resource* res = make(c, &wl_pointer_interface, wl_resource_get_version(r), id);
          if (!res) return;
          Compositor* o = OWNER(r);
          wl_resource_set_implementation(res, &pointerImpl, o, [](wl_resource* x) {
            I* q = I::of(OWNER(x));
            drop(q->pointers, x);
            for (auto* rp : q->relPointers) if (rp->pointer == x) rp->pointer = nullptr;
          });
          I::of(o)->pointers.push_back(res);
        },
    .get_keyboard =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          wl_resource* res = make(c, &wl_keyboard_interface, wl_resource_get_version(r), id);
          if (!res) return;
          Compositor* o = OWNER(r);
          I* p = I::of(o);
          wl_resource_set_implementation(res, &keyboardImpl, o, [](wl_resource* x) { drop(I::of(OWNER(x))->keyboards, x); });
          p->keyboards.push_back(res);
          wl_keyboard_send_keymap(res, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, p->keymapFd, p->keymapSize);
          if (wl_resource_get_version(res) >= 4) wl_keyboard_send_repeat_info(res, 30, 400);
          if (p->kbFocus && wl_resource_get_client(p->kbFocus->res) == c) p->sendEnter(res, p->kbFocus);
        },
    .get_touch =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          if (wl_resource* res = make(c, &wl_touch_interface, wl_resource_get_version(r), id))
            wl_resource_set_implementation(res, &touchImpl, nullptr, nullptr);
        },
    .release = destroyReq,
};

const struct wl_output_interface I::outputImpl = {.release = destroyReq};

// ---- clipboard, middle-click paste, drag and drop ------------------------------------------
const struct wl_data_source_interface I::dataSourceImpl = {
    .offer = [](wl_client*, wl_resource* r, const char* m) { ud<DataSource>(r)->mimes.push_back(m); },
    .destroy = destroyReq,
    .set_actions = [](wl_client*, wl_resource* r, uint32_t a) { ud<DataSource>(r)->actions = a; },
};
const struct wl_data_offer_interface I::dataOfferImpl = {
    .accept =
        [](wl_client*, wl_resource* r, uint32_t, const char* mime) {
          auto* o = ud<Offer>(r);
          if (!o->dnd || !o->src || o->dropped) return;
          o->accepted = mime;
          wl_data_source_send_target(o->src->res, mime);
        },
    .receive =
        [](wl_client*, wl_resource* r, const char* m, int fd) {
          auto* o = ud<Offer>(r);
          I* p = I::of(o->owner);
          DataSource* s = o->dnd || p->mayRead(r, o, p->selection) ? o->src : nullptr;
          if (s && s == &p->xSelection) { p->xwm.requestClipboard(m, fd); return; }
          if (s) wl_data_source_send_send(s->res, m, fd);
          ::close(fd);
        },
    .destroy = destroyReq,
    .finish =
        [](wl_client*, wl_resource* r) {
          auto* o = ud<Offer>(r);
          if (!o->dnd || !o->src || !o->dropped) return;
          if (wl_resource_get_version(o->src->res) >= 3) wl_data_source_send_dnd_finished(o->src->res);
          o->src = nullptr;
        },
    .set_actions =
        [](wl_client*, wl_resource* r, uint32_t actions, uint32_t preferred) {
          auto* o = ud<Offer>(r);
          if (!o->dnd || !o->src) return;
          uint32_t both = actions & o->src->actions;
          uint32_t pick = both & preferred ? both & preferred : both & -both;  // else the lowest common one: copy
          if (pick == o->action) return;
          o->action = pick;
          wl_data_offer_send_action(r, pick);
          if (wl_resource_get_version(o->src->res) >= 3) wl_data_source_send_action(o->src->res, pick);
        },
};
wl_resource* I::makeOffer(wl_resource* dev, DataSource* src, bool dnd) {
  wl_resource* r = make(wl_resource_get_client(dev), &wl_data_offer_interface, wl_resource_get_version(dev), 0);
  if (!r) return nullptr;
  auto* o = new Offer{self, r, src, dnd};
  offers.push_back(o);
  wl_resource_set_implementation(r, &dataOfferImpl, o, [](wl_resource* x) {
    auto* q = ud<Offer>(x);
    I* p = I::of(q->owner);
    if (q->dnd && q->dropped && q->src) {  // gone without finishing: old clients are done, newer ones gave up
      bool v3 = wl_resource_get_version(q->src->res) >= 3;
      if (v3 && wl_resource_get_version(x) >= 3) wl_data_source_send_cancelled(q->src->res);
      else if (v3) wl_data_source_send_dnd_finished(q->src->res);
    }
    drop(p->offers, q);
    delete q;
  });
  wl_data_device_send_data_offer(dev, r);
  for (auto& m : src->mimes) wl_data_offer_send_offer(r, m.c_str());
  if (dnd && wl_resource_get_version(r) >= 3) wl_data_offer_send_source_actions(r, src->actions);
  return r;
}
void I::sendSelection(wl_resource* dev) { wl_data_device_send_selection(dev, selection ? makeOffer(dev, selection, false) : nullptr); }
static void announce(I* p) {
  p->each(p->dataDevices, p->kbFocus, [&](wl_resource* d) { p->sendSelection(d); });
}
void I::setSelection(DataSource* n) {
  if (selection && selection != n && selection->res) wl_data_source_send_cancelled(selection->res);
  selection = n;
  announce(this);
}

void I::dragLeave() {
  if (drag.target) each(dataDevices, drag.target, [](wl_resource* d) { wl_data_device_send_leave(d); });
  bool had = false;
  for (auto* o : offers)  // one for each of its data devices
    if (o->dnd && o->src && o->src == drag.src && !o->dropped) o->src = nullptr, had = true;
  if (had) wl_data_source_send_target(drag.src->res, nullptr);
  drag.target = nullptr;
}
void I::dragMotion(double x, double y, uint32_t ms) {
  int ox = 0, oy = 0;
  Surface* hit = hitTest(x, y, ox, oy);
  if (hit && !drag.src && wl_resource_get_client(hit->res) != drag.client) hit = nullptr;  // private to its app
  if (drag.icon) touch(byId(ptrWin));
  auto lx = wl_fixed_from_double(x - ox), ly = wl_fixed_from_double(y - oy);
  if (hit == drag.target) {
    if (hit) each(dataDevices, hit, [&](wl_resource* d) { wl_data_device_send_motion(d, ms, lx, ly); });
    return;
  }
  dragLeave();
  drag.target = hit;
  if (hit)
    each(dataDevices, hit, [&](wl_resource* d) {
      wl_resource* o = drag.src ? makeOffer(d, drag.src, true) : nullptr;
      wl_data_device_send_enter(d, serial(), hit->res, lx, ly, o);
    });
}
void I::endDrag(bool dropped) {
  if (!drag.active) return;
  bool v3 = drag.src && wl_resource_get_version(drag.src->res) >= 3;
  Offer* o = nullptr;  // the one that was accepted
  for (auto* q : offers)
    if (drag.src && q->dnd && q->src == drag.src && !q->dropped && q->accepted && (!v3 || wl_resource_get_version(q->res) < 3 || q->action)) o = q;
  bool ok = dropped && drag.target && (!drag.src || o);
  if (ok) {
    if (o) o->dropped = true;
    each(dataDevices, drag.target, [](wl_resource* d) { wl_data_device_send_drop(d); });
    if (v3) wl_data_source_send_dnd_drop_performed(drag.src->res);
  }
  dragLeave();
  if (!ok && drag.src) wl_data_source_send_cancelled(drag.src->res);
  drag = {};
  touch(byId(ptrWin));
}

const struct wl_data_device_interface I::dataDeviceImpl = {
    .start_drag =
        [](wl_client* c, wl_resource* r, wl_resource* src, wl_resource* origin, wl_resource* icon, uint32_t) {
          I* p = I::of(OWNER(r));
          bool ours = p->ptrFocus && !p->buttons.empty() && !p->drag.active && wl_resource_get_client(p->ptrFocus->res) == c && wl_resource_get_client(origin) == c;
          if (!ours) {
            if (src) wl_data_source_send_cancelled(src);
            return;
          }
          p->drag = {true, c, src ? ud<DataSource>(src) : nullptr, icon ? ud<Surface>(icon) : nullptr};
          p->setPointerFocus(nullptr, 0, 0);
          p->dragMotion(p->ptrX, p->ptrY, 0);
        },
    .set_selection =
        [](wl_client* c, wl_resource* r, wl_resource* src, uint32_t) {
          I* p = I::of(OWNER(r));
          if (!p->kbFocus || wl_resource_get_client(p->kbFocus->res) != c) return;  // only the focused app
          auto* n = src ? ud<DataSource>(src) : nullptr;
          p->setSelection(n);
          p->xwm.offerClipboard(n ? n->mimes : std::vector<std::string>{});
        },
    .release = destroyReq,
};
const struct wl_data_device_manager_interface I::ddmImpl = {
    .create_data_source =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          wl_resource* res = make(c, &wl_data_source_interface, wl_resource_get_version(r), id);
          if (!res) return;
          auto* s = new DataSource;
          s->res = res;
          s->owner = OWNER(r);
          wl_resource_set_implementation(res, &dataSourceImpl, s, [](wl_resource* x) {
            auto* q = ud<DataSource>(x);
            I* p = I::of(q->owner);
            for (auto* o : p->offers) if (o->src == q) o->src = nullptr;
            if (p->drag.src == q) {
              p->drag.src = nullptr;
              p->endDrag(false);
            }
            if (p->selection == q) {
              p->selection = nullptr;
              announce(p);
              p->xwm.offerClipboard({});
            }
            delete q;
          });
        },
    .get_data_device =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*) {
          wl_resource* res = make(c, &wl_data_device_interface, wl_resource_get_version(r), id);
          if (!res) return;
          I* p = I::of(OWNER(r));
          wl_resource_set_implementation(res, &dataDeviceImpl, OWNER(r), [](wl_resource* x) {
            I* q = I::of(OWNER(x));
            drop(q->dataDevices, x);
            if (q->drag.active && !q->drag.src && q->drag.client == wl_resource_get_client(x)) q->endDrag(false);  // no source tells us when that app goes
          });
          p->dataDevices.push_back(res);
          if (p->kbFocus && wl_resource_get_client(p->kbFocus->res) == c) p->sendSelection(res);
        },
};

// Selected text, pasted with the middle button. Wayland apps only.
const struct zwp_primary_selection_source_v1_interface I::primSourceImpl = {
    .offer = [](wl_client*, wl_resource* r, const char* m) { ud<DataSource>(r)->mimes.push_back(m); },
    .destroy = destroyReq,
};
const struct zwp_primary_selection_offer_v1_interface I::primOfferImpl = {
    .receive =
        [](wl_client*, wl_resource* r, const char* m, int fd) {
          auto* o = ud<Offer>(r);
          I* p = I::of(o->owner);
          if (p->mayRead(r, o, p->primary)) zwp_primary_selection_source_v1_send_send(o->src->res, m, fd);
          ::close(fd);
        },
    .destroy = destroyReq,
};
void I::sendPrimary(wl_resource* dev) {
  wl_resource* o = primary ? make(wl_resource_get_client(dev), &zwp_primary_selection_offer_v1_interface, 1, 0) : nullptr;
  if (o) {
    auto* of_ = new Offer{self, o, primary, false};
    offers.push_back(of_);
    wl_resource_set_implementation(o, &primOfferImpl, of_, [](wl_resource* x) {
      auto* q = ud<Offer>(x);
      drop(I::of(q->owner)->offers, q);
      delete q;
    });
    zwp_primary_selection_device_v1_send_data_offer(dev, o);
    for (auto& m : primary->mimes) zwp_primary_selection_offer_v1_send_offer(o, m.c_str());
  }
  zwp_primary_selection_device_v1_send_selection(dev, o);
}
void I::setPrimary(DataSource* n) {
  if (primary && primary != n) zwp_primary_selection_source_v1_send_cancelled(primary->res);
  primary = n;
  each(primDevices, kbFocus, [&](wl_resource* d) { sendPrimary(d); });
}
const struct zwp_primary_selection_device_v1_interface I::primDeviceImpl = {
    .set_selection =
        [](wl_client* c, wl_resource* r, wl_resource* src, uint32_t) {
          I* p = I::of(OWNER(r));
          if (p->kbFocus && wl_resource_get_client(p->kbFocus->res) == c) p->setPrimary(src ? ud<DataSource>(src) : nullptr);
        },
    .destroy = destroyReq,
};
const struct zwp_primary_selection_device_manager_v1_interface I::primManagerImpl = {
    .create_source =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          wl_resource* res = make(c, &zwp_primary_selection_source_v1_interface, 1, id);
          if (!res) return;
          auto* s = new DataSource;
          s->res = res;
          s->owner = OWNER(r);
          wl_resource_set_implementation(res, &primSourceImpl, s, [](wl_resource* x) {
            auto* q = ud<DataSource>(x);
            I* p = I::of(q->owner);
            for (auto* o : p->offers) if (o->src == q) o->src = nullptr;
            if (p->primary == q) p->primary = nullptr, p->setPrimary(nullptr);
            delete q;
          });
        },
    .get_device =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*) {
          wl_resource* res = make(c, &zwp_primary_selection_device_v1_interface, 1, id);
          if (!res) return;
          I* p = I::of(OWNER(r));
          wl_resource_set_implementation(res, &primDeviceImpl, OWNER(r), [](wl_resource* x) { drop(I::of(OWNER(x))->primDevices, x); });
          p->primDevices.push_back(res);
          if (p->kbFocus && wl_resource_get_client(p->kbFocus->res) == c) p->sendPrimary(res);
        },
    .destroy = destroyReq,
};

// ---- keeping the screen awake -----------------------------------------------------------------
const struct zwp_idle_inhibitor_v1_interface I::inhibitorImpl = {.destroy = destroyReq};
const struct zwp_idle_inhibit_manager_v1_interface I::inhibitManagerImpl = {
    .destroy = destroyReq,
    .create_inhibitor =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* sr) {
          wl_resource* res = make(c, &zwp_idle_inhibitor_v1_interface, 1, id);
          if (!res) return;
          I* p = I::of(OWNER(r));
          p->inhibitors[res] = ud<Surface>(sr);
          wl_resource_set_implementation(res, &inhibitorImpl, OWNER(r), [](wl_resource* x) { I::of(OWNER(x))->inhibitors.erase(x); });
        },
};

// ---- linux-dmabuf -------------------------------------------------------------------
const struct wl_buffer_interface I::bufferImpl = {.destroy = destroyReq};

std::shared_ptr<DmaBuf> I::import(DmaParams& p, int w, int h, uint32_t format, uint32_t flags) {
  static const EGLint attr[4][5] = {
      {EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
      {EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT},
      {EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT},
      {EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT},
  };
  if (p.planes[0].fd < 0 || w <= 0 || h <= 0) return nullptr;
  std::vector<EGLint> a{EGL_WIDTH, w, EGL_HEIGHT, h, EGL_LINUX_DRM_FOURCC_EXT, EGLint(format)};
  for (int i = 0; i < 4 && p.planes[i].fd >= 0; ++i) {
    auto& pl = p.planes[i];
    a.insert(a.end(), {attr[i][0], pl.fd, attr[i][1], EGLint(pl.offset), attr[i][2], EGLint(pl.stride)});
    if (pl.mod != kModInvalid)
      a.insert(a.end(), {attr[i][3], EGLint(pl.mod & 0xffffffff), attr[i][4], EGLint(pl.mod >> 32)});
  }
  a.push_back(EGL_NONE);
  auto b = std::make_shared<DmaBuf>();
  b->dpy = egl;
  b->image = eglCreateImageKHR(egl, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, a.data());
  if (b->image == EGL_NO_IMAGE_KHR) return nullptr;
  glGenTextures(1, &b->tex);
  glBindTexture(GL_TEXTURE_2D, b->tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  while (glGetError()) {}
  glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, b->image);
  if (glGetError()) return nullptr;
  b->w = w;
  b->h = h;
  b->alpha = format == kARGB || format == kABGR;
  b->yInvert = flags & ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT;
  return b;
}

struct OwnedParams : DmaParams { Compositor* owner; };

void I::createBuffer(wl_client* c, wl_resource* r, uint32_t id, int w, int h, uint32_t fmt, uint32_t flags) {
  auto* p = ud<OwnedParams>(r);
  if (p->used) { wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "params already used"); return; }
  p->used = true;
  auto buf = of(p->owner)->import(*p, w, h, fmt, flags);
  if (!buf) {
    if (id) wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER, "import failed");
    else zwp_linux_buffer_params_v1_send_failed(r);
    return;
  }
  wl_resource* res = make(c, &wl_buffer_interface, 1, id);
  if (!res) return;
  wl_resource_set_implementation(res, &bufferImpl, new std::shared_ptr<DmaBuf>(buf), [](wl_resource* x) { delete ud<std::shared_ptr<DmaBuf>>(x); });
  if (!id) zwp_linux_buffer_params_v1_send_created(r, res);
}

const struct zwp_linux_buffer_params_v1_interface I::paramsImpl = {
    .destroy = destroyReq,
    .add =
        [](wl_client*, wl_resource* r, int fd, uint32_t plane, uint32_t off, uint32_t stride, uint32_t hi, uint32_t lo) {
          auto* p = ud<OwnedParams>(r);
          if (plane >= 4 || p->planes[plane].fd >= 0) {
            ::close(fd);
            wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX, "bad plane");
            return;
          }
          p->planes[plane] = {fd, off, stride, uint64_t(hi) << 32 | lo};
        },
    .create = [](wl_client* c, wl_resource* r, int w, int h, uint32_t f, uint32_t fl) { createBuffer(c, r, 0, w, h, f, fl); },
    .create_immed = [](wl_client* c, wl_resource* r, uint32_t id, int w, int h, uint32_t f, uint32_t fl) { createBuffer(c, r, id, w, h, f, fl); },
};
const struct zwp_linux_dmabuf_feedback_v1_interface I::feedbackImpl = {.destroy = destroyReq};

void I::sendFeedback(wl_client* c, uint32_t id, int version, Compositor* o) {
  wl_resource* f = make(c, &zwp_linux_dmabuf_feedback_v1_interface, version, id);
  if (!f) return;
  I* p = of(o);
  wl_resource_set_implementation(f, &feedbackImpl, nullptr, nullptr);
  zwp_linux_dmabuf_feedback_v1_send_format_table(f, p->formatFd, p->formats.size() * sizeof(FormatMod));
  wl_array dev, idx;
  wl_array_init(&dev);
  push(&dev, p->device);
  wl_array_init(&idx);
  for (size_t i = 0; i < p->formats.size(); ++i) push(&idx, uint16_t(i));
  zwp_linux_dmabuf_feedback_v1_send_main_device(f, &dev);
  zwp_linux_dmabuf_feedback_v1_send_tranche_target_device(f, &dev);
  zwp_linux_dmabuf_feedback_v1_send_tranche_flags(f, 0);
  zwp_linux_dmabuf_feedback_v1_send_tranche_formats(f, &idx);
  zwp_linux_dmabuf_feedback_v1_send_tranche_done(f);
  zwp_linux_dmabuf_feedback_v1_send_done(f);
  wl_array_release(&dev);
  wl_array_release(&idx);
}

const struct zwp_linux_dmabuf_v1_interface I::dmabufImpl = {
    .destroy = destroyReq,
    .create_params =
        [](wl_client* c, wl_resource* r, uint32_t id) {
          wl_resource* res = make(c, &zwp_linux_buffer_params_v1_interface, wl_resource_get_version(r), id);
          if (!res) return;
          auto* p = new OwnedParams;
          p->owner = OWNER(r);
          wl_resource_set_implementation(res, &paramsImpl, p, [](wl_resource* x) { delete ud<OwnedParams>(x); });
        },
    .get_default_feedback = [](wl_client* c, wl_resource* r, uint32_t id) { sendFeedback(c, id, wl_resource_get_version(r), OWNER(r)); },
    .get_surface_feedback = [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*) { sendFeedback(c, id, wl_resource_get_version(r), OWNER(r)); },
};

// ---- viewporter, decorations -----------------------------------------------------------
const struct wp_viewport_interface I::viewportImpl = {
    .destroy = destroyReq,
    .set_source =
        [](wl_client*, wl_resource* r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w, wl_fixed_t h) {
          if (auto* s = ud<Surface>(r)) {
            const wl_fixed_t none = wl_fixed_from_int(-1);
            if ((x != none || y != none || w != none || h != none) && (x < 0 || y < 0 || w <= 0 || h <= 0)) {
              wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "bad source rectangle");
              return;
            }
            auto& v = s->pending.vp;
            v.sx = wl_fixed_to_double(x), v.sy = wl_fixed_to_double(y), v.sw = wl_fixed_to_double(w), v.sh = wl_fixed_to_double(h);
          }
        },
    .set_destination =
        [](wl_client*, wl_resource* r, int w, int h) {
          auto* s = ud<Surface>(r);
          if (!s) return;
          if ((w != -1 || h != -1) && (w <= 0 || h <= 0)) wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "bad destination size");
          else s->pending.vp.dw = w, s->pending.vp.dh = h;
        },
};
const struct wp_viewporter_interface I::viewporterImpl = {
    .destroy = destroyReq,
    .get_viewport =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* sr) {
          auto* s = ud<Surface>(sr);
          if (s->vpRes) { wl_resource_post_error(r, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS, "viewport exists"); return; }
          if ((s->vpRes = make(c, &wp_viewport_interface, wl_resource_get_version(r), id)))
            wl_resource_set_implementation(s->vpRes, &viewportImpl, s, viewportGone);
        },
};
// The TV bezel is the window frame, so ask clients not to draw their own.
static void decoMode(wl_client*, wl_resource* r) { zxdg_toplevel_decoration_v1_send_configure(r, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE); }
const struct zxdg_toplevel_decoration_v1_interface I::decoImpl = {
    .destroy = destroyReq,
    .set_mode = [](wl_client* c, wl_resource* r, uint32_t) { decoMode(c, r); },
    .unset_mode = decoMode,
};
const struct zxdg_decoration_manager_v1_interface I::decoManagerImpl = {
    .destroy = destroyReq,
    .get_toplevel_decoration =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource*) {
          if (wl_resource* res = make(c, &zxdg_toplevel_decoration_v1_interface, wl_resource_get_version(r), id)) {
            wl_resource_set_implementation(res, &decoImpl, nullptr, nullptr);
            decoMode(c, res);
          }
        },
};

// ---- Xwayland surfaces -------------------------------------------------------------------
const struct xwayland_surface_v1_interface I::xsurfaceImpl = {
    .set_serial = [](wl_client*, wl_resource* r, uint32_t lo, uint32_t hi) { if (auto* s = ud<Surface>(r)) s->xPendSerial = uint64_t(hi) << 32 | lo; },
    .destroy = destroyReq,
};
const struct xwayland_shell_v1_interface I::xshellImpl = {
    .destroy = destroyReq,
    .get_xwayland_surface =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* sr) {
          auto* s = ud<Surface>(sr);
          if (s->xwlRes || s->xdg || s->subRes) { wl_resource_post_error(r, XWAYLAND_SHELL_V1_ERROR_ROLE, "surface already has a role"); return; }
          if (!(s->xwlRes = make(c, &xwayland_surface_v1_interface, wl_resource_get_version(r), id))) return;
          wl_resource_set_implementation(s->xwlRes, &xsurfaceImpl, s, [](wl_resource* x) { if (auto* q = ud<Surface>(x)) q->xwlRes = nullptr; });
        },
};

// ---- pointer lock and raw motion -----------------------------------------------------------
const struct zwp_locked_pointer_v1_interface I::lockedImpl = {
    .destroy = destroyReq,
    .set_cursor_position_hint =
        [](wl_client*, wl_resource* r, wl_fixed_t x, wl_fixed_t y) {
          auto* k = ud<Constraint>(r);
          I* p = I::of(k->owner);
          if (p->active != k) return;
          p->hintSet = true;
          p->hintX = p->focusOffX + wl_fixed_to_double(x);
          p->hintY = p->focusOffY + wl_fixed_to_double(y);
        },
    .set_region = [](wl_client*, wl_resource*, wl_resource*) {},
};
const struct zwp_confined_pointer_v1_interface I::confinedImpl = {
    .destroy = destroyReq,
    .set_region = [](wl_client*, wl_resource*, wl_resource*) {},  // the whole surface is close enough
};
void I::constrain(wl_client* c, wl_resource* r, uint32_t id, wl_resource* sr, uint32_t lifetime, bool lock) {
  I* p = of(OWNER(r));
  auto* s = ud<Surface>(sr);
  for (auto* k : p->constraints)
    if (k->s == s) { wl_resource_post_error(r, ZWP_POINTER_CONSTRAINTS_V1_ERROR_ALREADY_CONSTRAINED, "surface already constrained"); return; }
  wl_resource* res = make(c, lock ? &zwp_locked_pointer_v1_interface : &zwp_confined_pointer_v1_interface, wl_resource_get_version(r), id);
  if (!res) return;
  auto* k = new Constraint{OWNER(r), res, s, lock, lifetime == ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT};
  p->constraints.push_back(k);
  wl_resource_set_implementation(res, lock ? static_cast<const void*>(&lockedImpl) : &confinedImpl, k, [](wl_resource* x) {
    auto* q = ud<Constraint>(x);
    I* o = I::of(q->owner);
    if (o->active == q) o->active = nullptr;
    drop(o->constraints, q);
    delete q;
  });
  p->updateConstraint();
}
const struct zwp_pointer_constraints_v1_interface I::constraintsImpl = {
    .destroy = destroyReq,
    .lock_pointer = [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* s, wl_resource*, wl_resource*, uint32_t l) { constrain(c, r, id, s, l, true); },
    .confine_pointer = [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* s, wl_resource*, wl_resource*, uint32_t l) { constrain(c, r, id, s, l, false); },
};
const struct zwp_relative_pointer_v1_interface I::relPointerImpl = {.destroy = destroyReq};
const struct zwp_relative_pointer_manager_v1_interface I::relManagerImpl = {
    .destroy = destroyReq,
    .get_relative_pointer =
        [](wl_client* c, wl_resource* r, uint32_t id, wl_resource* ptr) {
          wl_resource* res = make(c, &zwp_relative_pointer_v1_interface, wl_resource_get_version(r), id);
          if (!res) return;
          auto* rp = new RelPointer{OWNER(r), res, ptr};
          I::of(rp->owner)->relPointers.push_back(rp);
          wl_resource_set_implementation(res, &relPointerImpl, rp, [](wl_resource* x) {
            auto* q = ud<RelPointer>(x);
            drop(I::of(q->owner)->relPointers, q);
            delete q;
          });
        },
};

// ---- setup -------------------------------------------------------------------------------
bool I::initGl(std::string* err) {
  egl = eglGetCurrentDisplay();
  if (egl == EGL_NO_DISPLAY) { *err = "no current EGL context"; return false; }
  if (!epoxy_has_gl_extension("GL_EXT_texture_format_BGRA8888")) { *err = "GL lacks BGRA textures"; return false; }
  prog = glCreateProgram();
  for (GLuint s : {compile(GL_VERTEX_SHADER, kVS), compile(GL_FRAGMENT_SHADER, kFS)}) glAttachShader(prog, s), glDeleteShader(s);  // the program keeps them
  glLinkProgram(prog);
  GLint ok = 0;
  glGetProgramiv(prog, GL_LINK_STATUS, &ok);
  if (!ok) { *err = "compositor shader link failed"; return false; }
  uDst = glGetUniformLocation(prog, "dst");
  uSrc = glGetUniformLocation(prog, "src");
  uOpaque = glGetUniformLocation(prog, "opaque");
  glGenVertexArrays(1, &vao);

  if (!epoxy_has_egl_extension(egl, "EGL_EXT_image_dma_buf_import_modifiers") || !epoxy_has_gl_extension("GL_OES_EGL_image")) return true;
  for (uint32_t f : {kARGB, kXRGB, kABGR, kXBGR}) {
    EGLint n = 0;
    eglQueryDmaBufModifiersEXT(egl, f, 0, nullptr, nullptr, &n);
    std::vector<EGLuint64KHR> mods(n);
    std::vector<EGLBoolean> ext(n);
    if (n) eglQueryDmaBufModifiersEXT(egl, f, n, mods.data(), ext.data(), &n);
    for (int i = 0; i < n; ++i) if (!ext[i]) formats.push_back({f, 0, mods[i]});
    formats.push_back({f, 0, kModInvalid});
  }
  EGLAttrib devAttr = 0;
  const char* node = nullptr;
  if (eglQueryDisplayAttribEXT(egl, EGL_DEVICE_EXT, &devAttr) && devAttr) {
    auto dev = reinterpret_cast<EGLDeviceEXT>(devAttr);
    node = eglQueryDeviceStringEXT(dev, EGL_DRM_RENDER_NODE_FILE_EXT);
  }
  struct stat sb;
  if (!node || stat(node, &sb)) return true;  // software GL: shm only
  device = sb.st_rdev;
  formatFd = memfd("cabin-formats", formats.data(), formats.size() * sizeof(FormatMod));
  dmabufOk = formatFd >= 0;
  return true;
}

bool I::initKeymap(std::string* err) {
  xkbCtx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  return loadKeymap(err);
}
// Also when the host's changes while we run. On failure all stays as it was.
bool I::loadKeymap(std::string* err) {
  xkb_keymap* keymap = nullptr;
  if (xkbCtx && !keymapText.empty()) keymap = xkb_keymap_new_from_string(xkbCtx, keymapText.c_str(), XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
  if (xkbCtx && !keymap) keymap = xkb_keymap_new_from_names(xkbCtx, nullptr, XKB_KEYMAP_COMPILE_NO_FLAGS);  // honours XKB_DEFAULT_*
  if (!keymap) { *err = "cannot build the keymap (check XKB_DEFAULT_LAYOUT)"; return false; }
  xkb_state* st = xkb_state_new(keymap);
  char* str = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
  size_t size = str ? strlen(str) + 1 : 0;
  int fd = str && st ? memfd("cabin-keymap", str, size) : -1;
  free(str);
  if (fd < 0) {
    if (st) xkb_state_unref(st);
    xkb_keymap_unref(keymap);
    *err = "cannot share the keymap";
    return false;
  }
  if (xkb) xkb_state_unref(xkb);
  if (this->keymap) xkb_keymap_unref(this->keymap);
  if (keymapFd >= 0) ::close(keymapFd);
  xkb = st, this->keymap = keymap, keymapFd = fd, keymapSize = size;
  return true;
}

template <const wl_interface* Iface, const auto* Impl>
static void bindSimple(wl_client* c, void* data, uint32_t v, uint32_t id) {
  if (wl_resource* r = make(c, Iface, v, id)) wl_resource_set_implementation(r, Impl, data, nullptr);
}

void I::globals() {
  auto add = [&](const wl_interface* i, int v, wl_global_bind_func_t f) { wl_global_create(dpy, i, v, self, f); };
  add(&wl_compositor_interface, 5, bindSimple<&wl_compositor_interface, &compositorImpl>);
  add(&wl_subcompositor_interface, 1, bindSimple<&wl_subcompositor_interface, &subcompositorImpl>);
  add(&xdg_wm_base_interface, 3, bindSimple<&xdg_wm_base_interface, &wmImpl>);
  add(&wl_data_device_manager_interface, 3, bindSimple<&wl_data_device_manager_interface, &ddmImpl>);
  add(&wp_viewporter_interface, 1, bindSimple<&wp_viewporter_interface, &viewporterImpl>);
  add(&zxdg_decoration_manager_v1_interface, 1, bindSimple<&zxdg_decoration_manager_v1_interface, &decoManagerImpl>);
  add(&zwp_pointer_constraints_v1_interface, 1, bindSimple<&zwp_pointer_constraints_v1_interface, &constraintsImpl>);
  add(&zwp_relative_pointer_manager_v1_interface, 1, bindSimple<&zwp_relative_pointer_manager_v1_interface, &relManagerImpl>);
  add(&zwp_primary_selection_device_manager_v1_interface, 1, bindSimple<&zwp_primary_selection_device_manager_v1_interface, &primManagerImpl>);
  add(&zwp_idle_inhibit_manager_v1_interface, 1, bindSimple<&zwp_idle_inhibit_manager_v1_interface, &inhibitManagerImpl>);
  xshell = wl_global_create(dpy, &xwayland_shell_v1_interface, 1, self, bindSimple<&xwayland_shell_v1_interface, &xshellImpl>);
  wl_display_set_global_filter(dpy, [](const wl_client* c, const wl_global* g, void* d) {
    auto* p = static_cast<I*>(d);
    return g != p->xshell || c == p->xclient;  // only Xwayland may claim X11 windows
  }, this);
  if (dmabufOk)  // version 4 clients read formats from feedback objects
    add(&zwp_linux_dmabuf_v1_interface, 4, [](wl_client* c, void* d, uint32_t v, uint32_t id) {
      wl_resource* r = make(c, &zwp_linux_dmabuf_v1_interface, v, id);
      if (!r) return;
      wl_resource_set_implementation(r, &dmabufImpl, d, nullptr);
      if (v >= 4) return;
      for (auto& f : of(static_cast<Compositor*>(d))->formats) {
        if (v == 3) zwp_linux_dmabuf_v1_send_modifier(r, f.format, f.mod >> 32, f.mod & 0xffffffff);
        else if (f.mod == kModInvalid) zwp_linux_dmabuf_v1_send_format(r, f.format);
      }
    });
  add(&wl_seat_interface, 7, [](wl_client* c, void* d, uint32_t v, uint32_t id) {
    wl_resource* r = make(c, &wl_seat_interface, v, id);
    if (!r) return;
    wl_resource_set_implementation(r, &seatImpl, d, nullptr);
    if (v >= 2) wl_seat_send_name(r, "cabin");
    wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
  });
  add(&wl_output_interface, 4, [](wl_client* c, void* d, uint32_t v, uint32_t id) {
    wl_resource* r = make(c, &wl_output_interface, v, id);
    if (!r) return;
    I* p = of(static_cast<Compositor*>(d));
    wl_resource_set_implementation(r, &outputImpl, d, nullptr);
    wl_output_send_geometry(r, 0, 0, 1210, 680, WL_OUTPUT_SUBPIXEL_NONE, "Cabin", "Living Room TV", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, p->W, p->H, p->refresh);
    if (v >= 2) wl_output_send_scale(r, 1);
    if (v >= 4) wl_output_send_name(r, "TV-1");
    if (v >= 2) wl_output_send_done(r);
  });
}

// ---- public API -----------------------------------------------------------------------------
Compositor::Compositor() : p(new Impl) { p->self = this; }

Compositor::~Compositor() {
  p->ev = {};
  if (p->dpy) {
    wl_display_destroy_clients(p->dpy);
    p->xwm.shutdown();  // holds event sources, so it goes before the display
    wl_display_destroy(p->dpy);
  }
  while (!p->targets.empty()) p->dropTarget(p->targets.begin()->first);
  if (p->prog) glDeleteProgram(p->prog);
  if (p->vao) glDeleteVertexArrays(1, &p->vao);
  if (p->xkb) xkb_state_unref(p->xkb);
  if (p->keymap) xkb_keymap_unref(p->keymap);
  if (p->xkbCtx) xkb_context_unref(p->xkbCtx);
  if (p->keymapFd >= 0) ::close(p->keymapFd);
  if (p->formatFd >= 0) ::close(p->formatFd);
}

bool Compositor::init(int w, int h, int refresh, const std::string& keymap, CompositorEvents ev, std::string* err) {
  p->keymapText = keymap;
  p->W = w;
  p->H = h;
  p->refresh = refresh;
  p->ev = std::move(ev);
  if (!p->initGl(err) || !p->initKeymap(err)) return false;
  p->dpy = wl_display_create();
  if (!p->dpy) { *err = "wl_display_create failed"; return false; }
  const char* sock = wl_display_add_socket_auto(p->dpy);
  if (!sock) { *err = "cannot create a Wayland socket (is XDG_RUNTIME_DIR set?)"; return false; }
  p->socket = sock;
  wl_display_init_shm(p->dpy);  // ARGB8888 and XRGB8888
  p->globals();

  I* i = p.get();
  XwmEvents x;
  x.started = [i](wl_client* c) { i->xclient = c; };
  x.stopped = [i] { i->xStopped(); };
  x.associate = [i](uint32_t win, uint64_t serial) { i->xSerials[serial] = win; i->associate(serial); };
  x.unmapped = [i](uint32_t win) {
    std::erase_if(i->xSerials, [&](auto& e) { return e.second == win; });
    if (auto* v = i->byXwin(win)) i->destroyX(v);
  };
  x.changed = [i](uint32_t win) { i->xChanged(win); };
  // Same rule as for Wayland apps: only the focused app may copy or paste.
  x.clipboard = [i](std::vector<std::string> mimes) {
    bool ours = i->selection == &i->xSelection;
    if (!ours && !(i->kbFocus && i->kbFocus->xdg && i->kbFocus->xdg->xwin)) return;
    i->xSelection.mimes = std::move(mimes);
    i->setSelection(i->xSelection.mimes.empty() ? nullptr : &i->xSelection);
  };
  x.sendClipboard = [i](const std::string& mime, int fd) {
    bool ok = i->selection && i->selection->res && i->kbFocus && i->kbFocus->xdg && i->kbFocus->xdg->xwin;
    if (ok) wl_data_source_send_send(i->selection->res, mime.c_str(), fd);
    ::close(fd);
    return ok;
  };
  std::string xerr;
  if (p->xwm.init(p->dpy, w, h, std::move(x), &xerr)) p->xOk = true;
  else std::fprintf(stderr, "cabin: X11 apps disabled: %s\n", xerr.c_str());
  return true;
}

bool Compositor::paste(int fd) {
  if (DataSource* s = p->selection)
    for (const char* m : {"text/plain;charset=utf-8", "UTF8_STRING", "text/plain"})
      if (std::find(s->mimes.begin(), s->mimes.end(), m) != s->mimes.end()) {
        if (s == &p->xSelection) { p->xwm.requestClipboard(m, fd); return true; }
        wl_data_source_send_send(s->res, m, fd);
        ::close(fd);
        return true;
      }
  ::close(fd);
  return false;
}

const std::string& Compositor::socketName() const { return p->socket; }
std::string Compositor::x11Display() const { return p->xOk ? p->xwm.display() : ""; }
const std::string& Compositor::x11Auth() const { return p->xwm.authFile(); }
const Cursor& Compositor::cursor() const { return p->cursor; }
bool Compositor::pointerLocked() const { return p->active && p->active->lock; }
bool Compositor::takeCursorHint(double* x, double* y) {
  if (!p->hintSet) return false;
  p->hintSet = false;
  *x = p->hintX, *y = p->hintY;
  return true;
}
void Compositor::pointerRelative(double dx, double dy, uint32_t ms) {
  if (!p->ptrFocus) return;
  wl_client* c = wl_resource_get_client(p->ptrFocus->res);
  uint64_t us = uint64_t(ms) * 1000;
  for (auto* rp : p->relPointers) {
    if (!rp->pointer || wl_resource_get_client(rp->res) != c) continue;
    wl_fixed_t x = wl_fixed_from_double(dx), y = wl_fixed_from_double(dy);
    zwp_relative_pointer_v1_send_relative_motion(rp->res, uint32_t(us >> 32), uint32_t(us), x, y, x, y);
    I::pframe(rp->pointer);
  }
}
bool Compositor::dmabufSupported() const { return p->dmabufOk; }
dev_t Compositor::gpu() const { return p->device; }
void Compositor::dispatch() {
  wl_event_loop_dispatch(wl_display_get_event_loop(p->dpy), 0);
  if (p->xOk) p->xwm.poll();
  wl_display_flush_clients(p->dpy);
}
void Compositor::flush() { wl_display_flush_clients(p->dpy); }

unsigned Compositor::texture(WindowId id) {
  auto it = p->targets.find(id);
  if (it == p->targets.end() || !p->byId(id)) return 0;
  auto& t = it->second;
  if (!t.tex) {
    glGenTextures(1, &t.tex);
    glBindTexture(GL_TEXTURE_2D, t.tex);
    int levels = 1;
    for (int m = std::max(p->W, p->H); m > 1; m >>= 1) ++levels;
    glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, p->W, p->H);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &t.fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
  }
  if (!t.dirty) return t.tex;
  t.dirty = false;
  glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
  glViewport(0, 0, p->W, p->H);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);  // Wayland alpha is premultiplied
  glClearColor(0.02f, 0.02f, 0.025f, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glUseProgram(p->prog);
  glBindVertexArray(p->vao);
  glActiveTexture(GL_TEXTURE0);
  auto list = p->layout(id);
  if (p->drag.icon && id == p->ptrWin) I::placeTree(p->drag.icon, int(p->ptrX), int(p->ptrY), list);
  for (auto& d : list) {
    Surface* s = d.s;
    if (s->texW < 1 || s->texH < 1) continue;
    float sx = 0, sy = 0, sw = 1, sh = 1;
    if (s->vp.sw > 0) {
      float bw = float(s->texW) / s->scale, bh = float(s->texH) / s->scale;
      sx = s->vp.sx / bw, sy = s->vp.sy / bh, sw = s->vp.sw / bw, sh = s->vp.sh / bh;
    }
    if (s->dmabuf && s->dmabuf->yInvert) sy = 1 - sy, sh = -sh;
    glBindTexture(GL_TEXTURE_2D, s->dmabuf ? s->dmabuf->tex : s->shmTex);
    glUniform4f(p->uDst, float(d.x) / p->W, float(d.y) / p->H, float(s->width()) / p->W, float(s->height()) / p->H);
    glUniform4f(p->uSrc, sx, sy, sw, sh);
    glUniform1f(p->uOpaque, s->alpha ? 0.f : 1.f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glDisable(GL_BLEND);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindTexture(GL_TEXTURE_2D, t.tex);
  glGenerateMipmap(GL_TEXTURE_2D);
  return t.tex;
}

bool Compositor::fresh(WindowId id) const {
  auto it = p->targets.find(id);
  return it != p->targets.end() && (it->second.dirty || !it->second.tex) && p->byId(id);
}

void Compositor::frameDone(WindowId id, uint32_t ms) {
  auto list = p->layout(id);
  if (p->cursorSurface && id == p->ptrWin) list.push_back({p->cursorSurface, 0, 0});  // animated cursors
  if (p->drag.icon && id == p->ptrWin) I::placeTree(p->drag.icon, 0, 0, list);
  for (auto& d : list) {
    wl_resource *cb, *tmp;
    wl_resource_for_each_safe(cb, tmp, &d.s->frames) {
      wl_callback_send_done(cb, ms);
      wl_resource_destroy(cb);
    }
  }
}

bool Compositor::info(WindowId id, WindowInfo* out) const {
  auto* x = p->byId(id);
  if (!x) return false;
  bool dma = false;
  for (auto& d : p->layout(id)) dma |= bool(d.s->dmabuf);
  *out = {x->title, x->appId, dma, false, x->commits};
  if (auto* w = x->xwin ? p->xwm.find(x->xwin) : nullptr) out->title = w->title, out->appId = w->cls, out->x11 = true;
  return true;
}

void Compositor::close(WindowId id) {
  auto* x = p->byId(id);
  if (x && x->top) xdg_toplevel_send_close(x->top);
  else if (x && x->xwin) p->xwm.close(x->xwin);
}

void Compositor::focus(WindowId id) {
  if (id == p->focusWin) return;
  p->closeMenus();
  p->endDrag(false);
  WindowId old = p->focusWin;
  p->setPointerFocus(nullptr, 0, 0);
  p->buttons.clear();
  p->setKeyboardFocus(nullptr);  // leave implies every key is up
  for (uint32_t k : p->keys) xkb_state_update_key(p->xkb, k + 8, XKB_KEY_UP);
  p->keys.clear();
  p->focusWin = p->byId(id) ? id : 0;
  for (WindowId w : {old, p->focusWin})
    if (auto* x = p->byId(w); x && x->configured) p->configure(x);
  p->refocus();
}

void Compositor::setKeymap(const std::string& text) {
  if (text.empty() || text == p->keymapText) return;
  std::string err, was = std::exchange(p->keymapText, text);
  if (!p->loadKeymap(&err)) {
    p->keymapText = was;
    std::fprintf(stderr, "cabin: keeping the old keymap: %s\n", err.c_str());
    return;
  }
  for (uint32_t k : p->keys) xkb_state_update_key(p->xkb, k + 8, XKB_KEY_DOWN);
  for (auto* k : p->keyboards) wl_keyboard_send_keymap(k, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, p->keymapFd, uint32_t(p->keymapSize));
  p->each(p->keyboards, p->kbFocus, [&](wl_resource* k) { p->sendMods(k); });
}

void Compositor::setLocks(bool caps, bool num, uint32_t layout) {
  auto bit = [&](const char* n, bool on) -> xkb_mod_mask_t {
    auto i = xkb_keymap_mod_get_index(p->keymap, n);
    return on && i != XKB_MOD_INVALID ? 1u << i : 0;
  };
  // Keys held right now stay held.
  xkb_state_update_mask(p->xkb, xkb_state_serialize_mods(p->xkb, XKB_STATE_MODS_DEPRESSED), xkb_state_serialize_mods(p->xkb, XKB_STATE_MODS_LATCHED), bit(XKB_MOD_NAME_CAPS, caps) | bit("Mod2", num), 0, 0, layout);
  p->each(p->keyboards, p->kbFocus, [&](wl_resource* k) { p->sendMods(k); });
}

void Compositor::pointerMotion(WindowId id, double x, double y, uint32_t ms) {
  if (!p->focusWin) return;
  bool held = !p->buttons.empty() && !p->drag.active;
  if (id != p->ptrWin && p->byId(id) && !held && !p->active) {
    if (p->drag.icon)
      p->touch(p->byId(p->ptrWin));
    p->ptrWin = id;
    p->xwm.raise(p->byId(id)->xwin);  // X11 sends the pointer to whichever window is on top
  }
  if (id == p->ptrWin) p->motion(x, y, ms);
}
bool Compositor::dragging() const { return p->drag.active; }
bool Compositor::keepsAwake(WindowId id) const {
  auto list = p->layout(id);
  for (auto& [r, s] : p->inhibitors)
    for (auto& d : list) if (d.s == s) return true;
  return false;
}
void Compositor::pointerLeave() { if (p->buttons.empty()) p->setPointerFocus(nullptr, 0, 0); }

void Compositor::pointerButton(uint32_t b, bool down, uint32_t ms) {
  if (down) {
    if (!p->focusWin) return;
    // A click outside an open menu dismisses the menu and is consumed.
    if (p->topGrab()) {
      auto* under = p->ptrFocus ? I::xdgOf(p->ptrFocus) : nullptr;
      bool inMenu = under && under->popup && under->grab;
      if (!inMenu) {
        p->closeMenus();
        return;
      }
    }
    if (!p->buttons.insert(b).second) return;
    if (auto* under = p->ptrFocus ? I::xdgOf(p->ptrFocus) : nullptr; under && under->isTop() && p->preferred != under->surface) {
      p->preferred = under->surface;  // click to focus among one app's windows
      p->refocus();
    }
  } else if (!p->buttons.erase(b)) {
    return;
  } else if (p->drag.active) {
    if (p->buttons.empty()) p->endDrag(true), p->motion(p->ptrX, p->ptrY, ms);
    return;
  }
  p->each(p->pointers, p->ptrFocus, [&](wl_resource* r) {
    wl_pointer_send_button(r, p->serial(), ms, b, down);
    I::pframe(r);
  });
}

void Compositor::pointerAxis(double dx, double dy, int clicksX, int clicksY, uint32_t ms) {
  p->each(p->pointers, p->ptrFocus, [&](wl_resource* r) {
    bool v5 = wl_resource_get_version(r) >= 5;
    if (v5) wl_pointer_send_axis_source(r, WL_POINTER_AXIS_SOURCE_WHEEL);
    struct { uint32_t axis; double v; int clicks; } both[] = {{0, dy, clicksY}, {1, dx, clicksX}};
    for (auto [axis, v, clicks] : both) {
      if (v == 0) continue;
      if (v5 && clicks) wl_pointer_send_axis_discrete(r, axis, clicks);
      wl_pointer_send_axis(r, ms, axis, wl_fixed_from_double(v * 15));
    }
    I::pframe(r);
  });
}

void Compositor::key(uint32_t k, bool down, uint32_t ms) {
  if (down ? (!p->kbFocus || !p->keys.insert(k).second) : !p->keys.erase(k)) return;
  auto changed = xkb_state_update_key(p->xkb, k + 8, down ? XKB_KEY_DOWN : XKB_KEY_UP);
  p->each(p->keyboards, p->kbFocus, [&](wl_resource* r) {
    wl_keyboard_send_key(r, p->serial(), ms, k, down);
    if (changed) p->sendMods(r);
  });
}

}  // namespace cabin
