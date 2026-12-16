#include "xwm.h"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server.h>
#include <xcb/composite.h>
#include <xcb/res.h>
#include <xcb/xcb.h>
#include <xcb/xcb_icccm.h>
#include <xcb/xfixes.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <list>
#include <map>

extern char** environ;

namespace cabin {
namespace {

#define ATOMS(X)                                                                                                   \
  X(WL_SURFACE_SERIAL) X(WM_PROTOCOLS) X(WM_DELETE_WINDOW) X(WM_TAKE_FOCUS) X(WM_STATE) X(WM_S0) X(UTF8_STRING)     \
  X(_NET_SUPPORTED) X(_NET_SUPPORTING_WM_CHECK) X(_NET_WM_NAME) X(_NET_ACTIVE_WINDOW) X(_NET_CLIENT_LIST)           \
  X(_NET_CLOSE_WINDOW) X(_NET_WM_PID) X(_NET_WM_STATE) X(_NET_WM_STATE_FULLSCREEN) X(_NET_WM_STATE_MAXIMIZED_VERT)  \
  X(_NET_WM_STATE_MAXIMIZED_HORZ) X(_NET_WM_STATE_FOCUSED) X(_NET_WM_WINDOW_TYPE) X(_NET_WM_WINDOW_TYPE_DIALOG)     \
  X(_NET_WM_WINDOW_TYPE_UTILITY) X(_NET_WM_WINDOW_TYPE_SPLASH) X(_NET_WM_WINDOW_TYPE_TOOLBAR)                       \
  X(_NET_WM_WINDOW_TYPE_NORMAL) X(_XWAYLAND_RANDR_EMU_MONITOR_RECTS) X(CLIPBOARD) X(TARGETS) X(INCR) X(TEXT)        \
  X(_CABIN_TARGETS) X(_CABIN_DATA)
enum AtomId {
#define X(n) A##n,
  ATOMS(X)
#undef X
      kAtoms
};
const char* const kAtomNames[kAtoms] = {
#define X(n) #n,
    ATOMS(X)
#undef X
};

const char* const kUtf8Mime = "text/plain;charset=utf-8";

template <class T> struct Reply {  // xcb replies are malloc'd
  T* r;
  explicit Reply(T* x) : r(x) {}
  ~Reply() { free(r); }
  Reply(const Reply&) = delete;
  T* operator->() const { return r; }
  explicit operator bool() const { return r; }
};

double now() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
}

}  // namespace

struct Xwm::Impl {
  wl_display* wl = nullptr;
  XwmEvents ev;
  int W = 0, H = 0;
  std::string auth, lockPath, sockPath;
  int number = -1, listenFd = -1;
  wl_event_source *listenSrc = nullptr, *retrySrc = nullptr;
  double startedAt = 0;
  int failures = 0;  // in a row

  // Running server
  pid_t pid = 0;
  wl_client* client = nullptr;
  struct ClientGone { wl_listener l{}; Impl* self = nullptr; } gone;
  int wmFd = -1, readyFd = -1;
  xcb_connection_t* c = nullptr;
  xcb_screen_t* screen = nullptr;
  xcb_window_t wm = 0;
  xcb_atom_t atom[kAtoms] = {};
  uint8_t xfixesBase = 0;
  uint32_t idMask = 0x1fffff;
  std::map<uint32_t, XWin> wins;
  std::vector<uint32_t> clients;  // managed and mapped, oldest first
  uint32_t focused = 0, wantFocus = 0;

  // Clipboard
  std::vector<std::string> offered;  // ours, while a Wayland app owns the clipboard
  bool haveOffer = false;
  struct Want { xcb_atom_t target; int fd; };
  std::deque<Want> wants;  // reads from the X11 owner, one at a time
  bool reading = false, incr = false;
  double readDeadline = 0;
  std::string inbound;
  struct Writer { Impl* self; int fd; std::string data; size_t off = 0; wl_event_source* src = nullptr; double deadline; };
  struct Reader { Impl* self; int fd; std::string data; xcb_selection_request_event_t req; wl_event_source* src = nullptr; double deadline; };
  std::list<Writer> writers;
  std::list<Reader> readers;

  // ---- display reservation and server process ---------------------------------
  static bool stale(const std::string& lock) {
    char buf[16] = {};
    int fd = open(lock.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    ::close(fd);
    int pid = n > 0 ? std::atoi(buf) : 0;
    return pid > 0 && kill(pid, 0) && errno == ESRCH;
  }
  bool reserve(std::string* err) {
    mkdir("/tmp/.X11-unix", 01777);  // normally exists already
    for (int n = 0; n < 64; ++n) {
      std::string lock = "/tmp/.X" + std::to_string(n) + "-lock", sock = "/tmp/.X11-unix/X" + std::to_string(n);
      int fd = open(lock.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0444);
      if (fd < 0) {
        if (!stale(lock)) continue;
        unlink(sock.c_str());  // left by a server that crashed
        if (unlink(lock.c_str())) continue;
        fd = open(lock.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0444);
        if (fd < 0) continue;
      }
      char pidBuf[16];
      int len = std::snprintf(pidBuf, sizeof pidBuf, "%10d\n", getpid());
      bool ok = write(fd, pidBuf, size_t(len)) == len;
      ::close(fd);
      sockaddr_un a{};
      a.sun_family = AF_UNIX;
      std::strncpy(a.sun_path, sock.c_str(), sizeof a.sun_path - 1);
      int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
      // Servers without a lock file exist (containers); never steal a socket.
      if (ok && s >= 0 && access(sock.c_str(), F_OK) && !bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a)) {
        if (!listen(s, 64)) {
          number = n, listenFd = s, lockPath = lock, sockPath = sock;
          return true;
        }
        unlink(sock.c_str());
      }
      if (s >= 0) ::close(s);
      unlink(lock.c_str());
    }
    *err = "no free X11 display number";
    return false;
  }

  // Without a cookie any local user could connect to the display.
  bool writeAuth(std::string* err) {
    const char* dir = getenv("XDG_RUNTIME_DIR");
    auth = std::string(dir ? dir : "/tmp") + "/cabin-xauth-XXXXXX";
    int fd = mkostemp(auth.data(), O_CLOEXEC);  // created 0600
    unsigned char cookie[16];
    if (fd < 0 || getrandom(cookie, sizeof cookie, 0) != sizeof cookie) {
      if (fd >= 0) ::close(fd);
      *err = "cannot create the X11 access cookie";
      return false;
    }
    std::string e;
    auto field = [&](const std::string& s) { e += char(s.size() >> 8), e += char(s.size() & 255), e += s; };
    e += "\xff\xff";  // FamilyWild: valid for any address
    field(""), field(""), field("MIT-MAGIC-COOKIE-1"), field(std::string(reinterpret_cast<char*>(cookie), 16));
    bool ok = write(fd, e.data(), e.size()) == ssize_t(e.size());
    ::close(fd);
    if (!ok) *err = "cannot write the X11 access cookie";
    return ok;
  }

  void arm() {
    if (!listenSrc)
      listenSrc = wl_event_loop_add_fd(wl_display_get_event_loop(wl), listenFd, WL_EVENT_READABLE,
                                       [](int, uint32_t, void* d) { static_cast<Impl*>(d)->launch(); return 0; }, this);
  }

  // The client that woke us is still waiting, so listening again at once would start
  // a server that cannot run over and over. Waits longer each time.
  void retry() {
    int wait = std::min(30, 1 << std::min(failures++, 5));
    if (!retrySrc)
      retrySrc = wl_event_loop_add_timer(wl_display_get_event_loop(wl), [](void* d) {
        auto* self = static_cast<Impl*>(d);
        wl_event_source_remove(self->retrySrc);
        self->retrySrc = nullptr;
        self->arm();
        return 0;
      }, this);
    if (retrySrc) wl_event_source_timer_update(retrySrc, wait * 1000);
  }

  void launch() {  // the first client is waiting in the socket's backlog
    wl_event_source_remove(listenSrc);
    listenSrc = nullptr;
    int wls[2] = {-1, -1}, wms[2] = {-1, -1}, rdy[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, wls) || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, wms) ||
        pipe2(rdy, O_CLOEXEC | O_NONBLOCK)) {
      std::perror("cabin: Xwayland");
      for (int fd : {wls[0], wls[1], wms[0], wms[1], rdy[0], rdy[1]}) if (fd >= 0) ::close(fd);
      retry();
      return;
    }
    std::vector<std::string> args{"Xwayland", display(), "-rootless", "-auth", auth, "-listenfd", std::to_string(listenFd),
                                  "-displayfd", std::to_string(rdy[1]), "-wm", std::to_string(wms[1])};
    std::vector<std::string> env{"WAYLAND_SOCKET=" + std::to_string(wls[1])};
    for (char** e = environ; *e; ++e)
      if (std::strncmp(*e, "WAYLAND_", 8) && std::strncmp(*e, "DISPLAY=", 8)) env.push_back(*e);
    std::vector<char*> av, en;
    for (auto& s : args) av.push_back(s.data());
    for (auto& s : env) en.push_back(s.data());
    av.push_back(nullptr), en.push_back(nullptr);
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    posix_spawn_file_actions_init(&fa);
    posix_spawnattr_init(&at);
    for (int fd : {listenFd, rdy[1], wms[1], wls[1]}) posix_spawn_file_actions_adddup2(&fa, fd, fd);  // same number: clears close-on-exec
    sigset_t def;
    sigemptyset(&def);
    sigaddset(&def, SIGPIPE);
    sigaddset(&def, SIGUSR1);
    posix_spawnattr_setsigdefault(&at, &def);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSID);
    int e = posix_spawnp(&pid, "Xwayland", &fa, &at, av.data(), en.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    for (int fd : {wls[1], wms[1], rdy[1]}) ::close(fd);
    if (e) {
      if (!failures) std::fprintf(stderr, "cabin: cannot start Xwayland: %s\n", strerror(e));
      for (int fd : {wls[0], wms[0], rdy[0]}) ::close(fd);
      pid = 0;
      retry();
      return;
    }
    startedAt = now();
    wmFd = wms[0];
    readyFd = rdy[0];
    client = wl_client_create(wl, wls[0]);
    if (!client) {  // out of memory; without its connection the server exits by itself
      ::close(wls[0]);
      teardown();
      retry();
      return;
    }
    gone.self = this;
    gone.l.notify = [](wl_listener* l, void*) { reinterpret_cast<ClientGone*>(l)->self->stopped(); };
    wl_client_add_destroy_listener(client, &gone.l);
    ev.started(client);
  }

  void stopped() {
    client = nullptr;
    teardown();
    ev.stopped();
    if (now() - startedAt < 10) { retry(); return; }
    failures = 0;
    arm();  // the next X11 client gets a fresh server
  }

  void teardown() {
    if (pid > 0) kill(pid, SIGTERM);  // without its connections it may sleep on for good instead of ending
    pid = 0;
    for (auto& w : wants) ::close(w.fd);
    wants.clear();
    for (auto& w : writers) wl_event_source_remove(w.src), ::close(w.fd);
    for (auto& r : readers) wl_event_source_remove(r.src), ::close(r.fd);
    writers.clear(), readers.clear();
    reading = incr = false;
    wins.clear(), clients.clear();
    focused = 0;
    if (c) xcb_disconnect(c);  // also closes wmFd
    else if (wmFd >= 0) ::close(wmFd);
    c = nullptr;
    wmFd = -1;
    if (readyFd >= 0) ::close(readyFd);
    readyFd = -1;
  }

  // ---- window manager start-up ----------------------------------------------------
  void connect() {
    c = xcb_connect_to_fd(wmFd, nullptr);
    if (xcb_connection_has_error(c)) {
      std::fprintf(stderr, "cabin: cannot connect to Xwayland as window manager\n");
      return;
    }
    auto* setup = xcb_get_setup(c);
    idMask = setup->resource_id_mask;
    screen = xcb_setup_roots_iterator(setup).data;
    xcb_intern_atom_cookie_t ck[kAtoms];
    for (int i = 0; i < kAtoms; ++i) ck[i] = xcb_intern_atom(c, 0, uint16_t(strlen(kAtomNames[i])), kAtomNames[i]);
    for (int i = 0; i < kAtoms; ++i)
      if (Reply r(xcb_intern_atom_reply(c, ck[i], nullptr)); r) atom[i] = r->atom;

    uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_change_window_attributes(c, screen->root, XCB_CW_EVENT_MASK, &mask);
    xcb_composite_redirect_subwindows(c, screen->root, XCB_COMPOSITE_REDIRECT_MANUAL);

    wm = xcb_generate_id(c);
    uint32_t vals[] = {1, XCB_EVENT_MASK_PROPERTY_CHANGE};
    xcb_create_window(c, 0, wm, screen->root, -10, -10, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual,
                      XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK, vals);
    set(wm, A_NET_WM_NAME, atom[AUTF8_STRING], 8, "Cabin", 5);
    for (uint32_t w : {wm, screen->root}) set(w, A_NET_SUPPORTING_WM_CHECK, XCB_ATOM_WINDOW, 32, &wm, 1);
    xcb_atom_t sup[] = {atom[A_NET_WM_NAME], atom[A_NET_ACTIVE_WINDOW], atom[A_NET_CLIENT_LIST], atom[A_NET_CLOSE_WINDOW],
                        atom[A_NET_WM_STATE], atom[A_NET_WM_STATE_FULLSCREEN], atom[A_NET_WM_STATE_MAXIMIZED_VERT],
                        atom[A_NET_WM_STATE_MAXIMIZED_HORZ], atom[A_NET_WM_STATE_FOCUSED], atom[A_NET_SUPPORTING_WM_CHECK]};
    set(screen->root, A_NET_SUPPORTED, XCB_ATOM_ATOM, 32, sup, std::size(sup));
    xcb_set_selection_owner(c, wm, atom[AWM_S0], XCB_CURRENT_TIME);

    if (auto* x = xcb_get_extension_data(c, &xcb_xfixes_id); x && x->present) {
      xfixesBase = x->first_event;
      free(xcb_xfixes_query_version_reply(c, xcb_xfixes_query_version(c, 5, 0), nullptr));
      xcb_xfixes_select_selection_input(c, wm, atom[ACLIPBOARD],
                                        XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER | XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_WINDOW_DESTROY |
                                            XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_CLIENT_CLOSE);
    }
    if (haveOffer) xcb_set_selection_owner(c, wm, atom[ACLIPBOARD], XCB_CURRENT_TIME);
    xcb_flush(c);
  }

  void set(uint32_t w, AtomId a, xcb_atom_t type, uint8_t fmt, const void* d, size_t n) {
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, w, atom[a], type, fmt, uint32_t(n), d);
  }
  // Every question to the server that waits for its answer stops the room for a moment.
  // So ask for all properties first, and take the answers afterwards.
  using Asked = xcb_get_property_cookie_t;
  Asked ask(uint32_t w, xcb_atom_t a) { return xcb_get_property(c, 0, w, a, XCB_GET_PROPERTY_TYPE_ANY, 0, 4096); }
  std::string take(Asked q, xcb_atom_t* type = nullptr) {
    Reply r(xcb_get_property_reply(c, q, nullptr));
    if (type) *type = r ? r->type : 0;
    if (!r) return "";
    return std::string(static_cast<char*>(xcb_get_property_value(r.r)), size_t(xcb_get_property_value_length(r.r)));
  }
  std::string takeData(xcb_atom_t* type = nullptr) {  // a piece of the X11 clipboard; deletes it, which asks for the next
    return take(xcb_get_property(c, 1, wm, atom[A_CABIN_DATA], XCB_GET_PROPERTY_TYPE_ANY, 0, 0x1fffffff), type);
  }
  std::vector<uint32_t> take32(Asked q) {
    std::string s = take(q);
    std::vector<uint32_t> v(s.size() / 4);
    if (!v.empty()) memcpy(v.data(), s.data(), v.size() * 4);
    return v;
  }
  void message(uint32_t w, AtomId type, uint32_t d0, uint32_t d1 = 0) {
    xcb_client_message_event_t m{};
    m.response_type = XCB_CLIENT_MESSAGE;
    m.format = 32;
    m.window = w;
    m.type = atom[type];
    m.data.data32[0] = d0, m.data.data32[1] = d1;
    xcb_send_event(c, 0, w, 0, reinterpret_cast<char*>(&m));
  }

  // ---- window properties and placement -------------------------------------------------
  void readTitle(XWin& w) { title(w, ask(w.win, atom[A_NET_WM_NAME]), ask(w.win, XCB_ATOM_WM_NAME)); }
  void title(XWin& w, Asked name, Asked old) {
    std::string plain = take(old);
    w.title = take(name);
    if (w.title.empty()) w.title = plain;
    w.title.resize(std::min<size_t>(w.title.size(), 512));
  }
  void readHints(XWin& w) { hints(w, xcb_icccm_get_wm_normal_hints(c, w.win), xcb_icccm_get_wm_hints(c, w.win), ask(w.win, atom[AWM_PROTOCOLS])); }
  void hints(XWin& w, Asked normal, Asked wm_, Asked protocols) {
    xcb_size_hints_t sh{};
    w.maxW = w.maxH = 0;
    if (xcb_icccm_get_wm_normal_hints_reply(c, normal, &sh, nullptr) && (sh.flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE)) w.maxW = sh.max_width, w.maxH = sh.max_height;
    xcb_icccm_wm_hints_t wh{};
    w.takesInput = true;
    if (xcb_icccm_get_wm_hints_reply(c, wm_, &wh, nullptr) && (wh.flags & XCB_ICCCM_WM_HINT_INPUT)) w.takesInput = wh.input;
    w.takeFocus = w.canDelete = false;
    for (uint32_t a : take32(protocols)) {
      w.takeFocus |= a == atom[AWM_TAKE_FOCUS];
      w.canDelete |= a == atom[AWM_DELETE_WINDOW];
    }
  }
  void readEmu(XWin& w) { emu(w, ask(w.win, atom[A_XWAYLAND_RANDR_EMU_MONITOR_RECTS])); }
  void emu(XWin& w, Asked rects) {
    auto v = take32(rects);
    bool ok = v.size() >= 4 && v[2] > 0 && v[3] > 0 && int(v[2]) <= W && int(v[3]) <= H;
    w.emuW = ok ? int(v[2]) : 0;
    w.emuH = ok ? int(v[3]) : 0;
  }
  void readAll(XWin& w) {
    auto name = ask(w.win, atom[A_NET_WM_NAME]), oldName = ask(w.win, XCB_ATOM_WM_NAME), normal = xcb_icccm_get_wm_normal_hints(c, w.win),
         wmHints = xcb_icccm_get_wm_hints(c, w.win), protocols = ask(w.win, atom[AWM_PROTOCOLS]),
         rects = ask(w.win, atom[A_XWAYLAND_RANDR_EMU_MONITOR_RECTS]), cls = ask(w.win, XCB_ATOM_WM_CLASS),
         transient = ask(w.win, XCB_ATOM_WM_TRANSIENT_FOR), winType = ask(w.win, atom[A_NET_WM_WINDOW_TYPE]),
         state = ask(w.win, atom[A_NET_WM_STATE]), claimedPid = ask(w.win, atom[A_NET_WM_PID]);
    xcb_res_client_id_spec_t spec{w.win, XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID};
    auto realPid = xcb_res_query_client_ids(c, 1, &spec);

    title(w, name, oldName);
    hints(w, normal, wmHints, protocols);
    emu(w, rects);
    std::string k = take(cls);  // "instance\0class\0"
    std::string instance = k.c_str();
    w.cls = instance.size() < k.size() ? std::string(k.c_str() + instance.size() + 1) : "";
    if (w.cls.empty()) w.cls = instance;
    auto t = take32(transient);
    w.transientFor = !t.empty() && t[0] != screen->root && t[0] != w.win ? t[0] : 0;
    w.dialog = w.transientFor;
    if (auto ty = take32(winType); !ty.empty())
      for (auto a : {A_NET_WM_WINDOW_TYPE_DIALOG, A_NET_WM_WINDOW_TYPE_UTILITY, A_NET_WM_WINDOW_TYPE_SPLASH, A_NET_WM_WINDOW_TYPE_TOOLBAR})
        w.dialog |= ty[0] == atom[a];
    auto st = take32(state);
    w.fullscreen = std::find(st.begin(), st.end(), atom[A_NET_WM_STATE_FULLSCREEN]) != st.end();
    // The X server knows the real pid; _NET_WM_PID is whatever the app claims.
    w.pid = 0;
    if (Reply r(xcb_res_query_client_ids_reply(c, realPid, nullptr)); r)
      for (auto it = xcb_res_query_client_ids_ids_iterator(r.r); it.rem; xcb_res_client_id_value_next(&it))
        if ((it.data->spec.mask & XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID) && xcb_res_client_id_value_value_length(it.data) > 0)
          w.pid = pid_t(xcb_res_client_id_value_value(it.data)[0]);
    if (auto v = take32(claimedPid); !w.pid && !v.empty()) w.pid = pid_t(v[0]);
  }

  // Normal windows fill the TV; dialogs and fixed-size windows are centred.
  void place(XWin& w, int wantW, int wantH) {
    int nw = W, nh = H;
    if (w.fullscreen) {
      if (w.emuW) nw = w.emuW, nh = w.emuH;
    } else if (w.dialog) {
      nw = std::min(wantW, W), nh = std::min(wantH, H);
    } else {
      if (w.maxW > 0) nw = std::min(nw, w.maxW);
      if (w.maxH > 0) nh = std::min(nh, w.maxH);
    }
    nw = std::max(nw, 1), nh = std::max(nh, 1);
    int nx = w.fullscreen ? 0 : (W - nw) / 2, ny = w.fullscreen ? 0 : (H - nh) / 2;
    if (nx == w.x && ny == w.y && nw == w.w && nh == w.h) {
      xcb_configure_notify_event_t n{};  // ICCCM: a refused request still gets an answer
      n.response_type = XCB_CONFIGURE_NOTIFY;
      n.event = n.window = w.win;
      n.x = int16_t(nx), n.y = int16_t(ny), n.width = uint16_t(nw), n.height = uint16_t(nh);
      xcb_send_event(c, 0, w.win, XCB_EVENT_MASK_STRUCTURE_NOTIFY, reinterpret_cast<char*>(&n));
      return;
    }
    uint32_t v[] = {uint32_t(nx), uint32_t(ny), uint32_t(nw), uint32_t(nh), 0};
    xcb_configure_window(c, w.win, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT | XCB_CONFIG_WINDOW_BORDER_WIDTH, v);
    w.x = nx, w.y = ny, w.w = nw, w.h = nh;
  }

  void writeState(const XWin& w) {
    std::vector<xcb_atom_t> s;
    if (!w.dialog) s = {atom[A_NET_WM_STATE_MAXIMIZED_VERT], atom[A_NET_WM_STATE_MAXIMIZED_HORZ]};
    if (w.fullscreen) s.push_back(atom[A_NET_WM_STATE_FULLSCREEN]);
    if (w.win == focused) s.push_back(atom[A_NET_WM_STATE_FOCUSED]);
    set(w.win, A_NET_WM_STATE, XCB_ATOM_ATOM, 32, s.data(), s.size());
  }
  void wmState(uint32_t w, uint32_t st) {
    uint32_t v[2] = {st, 0};
    set(w, AWM_STATE, atom[AWM_STATE], 32, v, 2);
  }
  void clientList() { set(screen->root, A_NET_CLIENT_LIST, XCB_ATOM_WINDOW, 32, clients.data(), clients.size()); }

  void applyFocus() {
    if (!c) return;
    auto it = wins.find(wantFocus);
    uint32_t target = it != wins.end() && it->second.mapped ? wantFocus : 0;
    if (target == focused) return;
    uint32_t old = focused;
    focused = target;
    if (auto o = wins.find(old); o != wins.end() && o->second.mapped) writeState(o->second);
    if (target) {
      auto& w = it->second;
      if (w.takeFocus) message(target, AWM_PROTOCOLS, atom[AWM_TAKE_FOCUS], XCB_CURRENT_TIME);
      if (w.takesInput || !w.takeFocus) xcb_set_input_focus(c, XCB_INPUT_FOCUS_POINTER_ROOT, target, XCB_CURRENT_TIME);
      uint32_t above = XCB_STACK_MODE_ABOVE;
      xcb_configure_window(c, target, XCB_CONFIG_WINDOW_STACK_MODE, &above);
      writeState(w);
    } else {
      xcb_set_input_focus(c, XCB_INPUT_FOCUS_POINTER_ROOT, XCB_NONE, XCB_CURRENT_TIME);
    }
    set(screen->root, A_NET_ACTIVE_WINDOW, XCB_ATOM_WINDOW, 32, &target, 1);
  }

  // ---- events -------------------------------------------------------------------------
  void unmapped(XWin& w) {
    if (!w.mapped) return;
    w.mapped = false;
    clients.erase(std::remove(clients.begin(), clients.end(), w.win), clients.end());
    if (focused == w.win) focused = 0;
    ev.unmapped(w.win);
  }

  void handle(xcb_generic_event_t* g) {
    uint8_t type = g->response_type & 0x7f;
    auto get = [&](uint32_t w) -> XWin* { auto it = wins.find(w); return it == wins.end() ? nullptr : &it->second; };
    if (xfixesBase && type == xfixesBase + XCB_XFIXES_SELECTION_NOTIFY) {
      auto* e = reinterpret_cast<xcb_xfixes_selection_notify_event_t*>(g);
      if (e->selection != atom[ACLIPBOARD] || e->owner == wm) return;
      haveOffer = false;
      if (!e->owner) ev.clipboard({});
      else xcb_convert_selection(c, wm, atom[ACLIPBOARD], atom[ATARGETS], atom[A_CABIN_TARGETS], e->timestamp);
      return;
    }
    switch (type) {
      case XCB_CREATE_NOTIFY: {
        auto* e = reinterpret_cast<xcb_create_notify_event_t*>(g);
        if (e->window == wm) break;
        XWin& w = wins[e->window];
        w = {};
        w.win = e->window;
        w.x = e->x, w.y = e->y, w.w = e->width, w.h = e->height;
        w.overrideRedirect = e->override_redirect;
        uint32_t m = XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(c, e->window, XCB_CW_EVENT_MASK, &m);
        break;
      }
      case XCB_DESTROY_NOTIFY: {
        auto* e = reinterpret_cast<xcb_destroy_notify_event_t*>(g);
        if (auto* w = get(e->window)) unmapped(*w);
        if (wins.erase(e->window)) clientList();
        break;
      }
      case XCB_REPARENT_NOTIFY: {
        auto* e = reinterpret_cast<xcb_reparent_notify_event_t*>(g);
        if (e->parent != screen->root) {
          if (auto* w = get(e->window)) unmapped(*w);
          wins.erase(e->window);
        } else if (!get(e->window)) {
          XWin w;
          w.win = e->window;
          w.overrideRedirect = e->override_redirect;
          if (Reply r(xcb_get_geometry_reply(c, xcb_get_geometry(c, e->window), nullptr)); r) w.x = r->x, w.y = r->y, w.w = r->width, w.h = r->height;
          uint32_t m = XCB_EVENT_MASK_PROPERTY_CHANGE;
          xcb_change_window_attributes(c, e->window, XCB_CW_EVENT_MASK, &m);
          wins[e->window] = w;
        }
        break;
      }
      case XCB_MAP_REQUEST: {
        auto* e = reinterpret_cast<xcb_map_request_event_t*>(g);
        auto* w = get(e->window);
        if (!w) { xcb_map_window(c, e->window); break; }
        readAll(*w);
        place(*w, w->w, w->h);
        writeState(*w);
        wmState(w->win, XCB_ICCCM_WM_STATE_NORMAL);
        xcb_map_window(c, w->win);
        break;
      }
      case XCB_MAP_NOTIFY: {
        auto* e = reinterpret_cast<xcb_map_notify_event_t*>(g);
        auto* w = get(e->window);
        if (!w || w->mapped) break;
        w->mapped = true;
        w->overrideRedirect = e->override_redirect;
        if (w->overrideRedirect) readAll(*w);
        else clients.push_back(w->win), clientList();
        ev.changed(w->win);
        break;
      }
      case XCB_UNMAP_NOTIFY: {
        auto* e = reinterpret_cast<xcb_unmap_notify_event_t*>(g);
        auto* w = get(e->window);
        if (!w || !w->mapped) break;
        bool managed = !w->overrideRedirect;
        unmapped(*w);
        if (managed) wmState(e->window, XCB_ICCCM_WM_STATE_WITHDRAWN), clientList();
        break;
      }
      case XCB_CONFIGURE_REQUEST: {
        auto* e = reinterpret_cast<xcb_configure_request_event_t*>(g);
        auto* w = get(e->window);
        if (w && w->mapped && !w->overrideRedirect) {
          place(*w, e->value_mask & XCB_CONFIG_WINDOW_WIDTH ? e->width : w->w, e->value_mask & XCB_CONFIG_WINDOW_HEIGHT ? e->height : w->h);
          ev.changed(w->win);
          break;
        }
        uint32_t v[5];
        int n = 0;
        uint16_t m = e->value_mask & (XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT | XCB_CONFIG_WINDOW_BORDER_WIDTH);
        if (m & XCB_CONFIG_WINDOW_X) v[n++] = uint32_t(e->x);
        if (m & XCB_CONFIG_WINDOW_Y) v[n++] = uint32_t(e->y);
        if (m & XCB_CONFIG_WINDOW_WIDTH) v[n++] = e->width;
        if (m & XCB_CONFIG_WINDOW_HEIGHT) v[n++] = e->height;
        if (m & XCB_CONFIG_WINDOW_BORDER_WIDTH) v[n++] = e->border_width;
        xcb_configure_window(c, e->window, m, v);
        break;
      }
      case XCB_CONFIGURE_NOTIFY: {
        auto* e = reinterpret_cast<xcb_configure_notify_event_t*>(g);
        if (auto* w = get(e->window)) {
          // Managed windows move only when we say so; an older event must not undo that.
          if (w->overrideRedirect || !w->mapped) w->x = e->x, w->y = e->y, w->w = e->width, w->h = e->height;
          w->overrideRedirect = e->override_redirect;
          ev.changed(w->win);
        }
        break;
      }
      case XCB_PROPERTY_NOTIFY: {
        auto* e = reinterpret_cast<xcb_property_notify_event_t*>(g);
        if (e->window == wm) {
          if (incr && e->atom == atom[A_CABIN_DATA] && e->state == XCB_PROPERTY_NEW_VALUE) readChunk();
          break;
        }
        auto* w = get(e->window);
        if (!w || !w->mapped) break;
        if (e->atom == atom[A_NET_WM_NAME] || e->atom == XCB_ATOM_WM_NAME) readTitle(*w);
        else if (e->atom == XCB_ATOM_WM_NORMAL_HINTS || e->atom == XCB_ATOM_WM_HINTS || e->atom == atom[AWM_PROTOCOLS]) readHints(*w);
        else if (e->atom == atom[A_XWAYLAND_RANDR_EMU_MONITOR_RECTS]) {
          readEmu(*w);
          if (w->fullscreen && !w->overrideRedirect) place(*w, w->w, w->h);
        } else break;
        ev.changed(w->win);
        break;
      }
      case XCB_CLIENT_MESSAGE: clientMessage(reinterpret_cast<xcb_client_message_event_t*>(g)); break;
      case XCB_SELECTION_NOTIFY: selectionNotify(reinterpret_cast<xcb_selection_notify_event_t*>(g)); break;
      case XCB_SELECTION_REQUEST: selectionRequest(reinterpret_cast<xcb_selection_request_event_t*>(g)); break;
      case XCB_FOCUS_IN: break;
      default: break;  // including errors: windows routinely vanish mid-request
    }
  }

  void clientMessage(xcb_client_message_event_t* e) {
    auto it = wins.find(e->window);
    if (it == wins.end()) return;
    XWin& w = it->second;
    const uint32_t* d = e->data.data32;
    if (e->type == atom[AWL_SURFACE_SERIAL]) {
      ev.associate(w.win, uint64_t(d[1]) << 32 | d[0]);
    } else if (e->type == atom[A_NET_WM_STATE]) {
      if (d[1] != atom[A_NET_WM_STATE_FULLSCREEN] && d[2] != atom[A_NET_WM_STATE_FULLSCREEN]) return;
      w.fullscreen = d[0] == 2 ? !w.fullscreen : d[0] == 1;
      readEmu(w);
      if (w.mapped) place(w, w.w, w.h);
      writeState(w);
      ev.changed(w.win);
    } else if (e->type == atom[A_NET_CLOSE_WINDOW]) {
      close(w.win);
    }
  }

  void close(uint32_t win) {
    auto it = wins.find(win);
    if (!c || it == wins.end()) return;
    if (it->second.canDelete) message(win, AWM_PROTOCOLS, atom[AWM_DELETE_WINDOW], XCB_CURRENT_TIME);
    else xcb_kill_client(c, win);
    xcb_flush(c);
  }

  // ---- clipboard: X11 -> Wayland -----------------------------------------------------------
  void nextRead() {
    if (reading || wants.empty()) return;
    reading = true;
    incr = false;
    inbound.clear();
    readDeadline = now() + 5;
    xcb_delete_property(c, wm, atom[A_CABIN_DATA]);
    xcb_convert_selection(c, wm, atom[ACLIPBOARD], wants.front().target, atom[A_CABIN_DATA], XCB_CURRENT_TIME);
    xcb_flush(c);
  }
  void finishRead() {
    int fd = wants.front().fd;
    wants.pop_front();
    reading = incr = false;
    startWrite(fd, std::move(inbound));
    inbound.clear();
    nextRead();
  }
  void readChunk() {
    std::string s = takeData();
    readDeadline = now() + 5;
    bool tooMuch = inbound.size() + s.size() > (256u << 20);
    if (tooMuch) inbound.clear();  // nothing is better than a part that looks whole
    if (s.empty() || tooMuch) finishRead();
    else inbound += s;
  }
  void selectionNotify(xcb_selection_notify_event_t* e) {
    if (e->requestor != wm || e->selection != atom[ACLIPBOARD]) return;
    if (e->target == atom[ATARGETS]) {
      std::vector<std::string> mimes;
      if (e->property) {
        auto add = [&](std::string s) { if (std::find(mimes.begin(), mimes.end(), s) == mimes.end()) mimes.push_back(std::move(s)); };
        auto targets = take32(ask(wm, atom[A_CABIN_TARGETS]));
        std::vector<xcb_get_atom_name_cookie_t> names;
        for (uint32_t a : targets) names.push_back(xcb_get_atom_name(c, a));
        for (size_t i = 0; i < targets.size(); ++i) {
          Reply r(xcb_get_atom_name_reply(c, names[i], nullptr));
          if (targets[i] == atom[AUTF8_STRING]) { add(kUtf8Mime), add("text/plain"); continue; }
          if (!r) continue;
          std::string n(xcb_get_atom_name_name(r.r), size_t(xcb_get_atom_name_name_length(r.r)));
          if (n.find('/') != std::string::npos) add(n);
        }
      }
      ev.clipboard(mimes);
      return;
    }
    if (!reading || wants.empty() || e->target != wants.front().target) return;
    if (!e->property) { finishRead(); return; }
    xcb_atom_t type = 0;
    std::string s = takeData(&type);
    if (type == atom[AINCR]) { incr = true; return; }  // large data arrives in pieces
    inbound = std::move(s);
    finishRead();
  }
  void startWrite(int fd, std::string data) {
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);  // a slow reader must not freeze the room
    writers.push_back({this, fd, std::move(data), 0, nullptr, now() + 10});
    auto& w = writers.back();
    w.src = wl_event_loop_add_fd(wl_display_get_event_loop(wl), fd, WL_EVENT_WRITABLE, [](int f, uint32_t mask, void* d) {
      auto* q = static_cast<Writer*>(d);
      ssize_t n = 0;
      if (q->off < q->data.size()) n = write(f, q->data.data() + q->off, q->data.size() - q->off);
      if (n > 0) q->off += size_t(n), q->deadline = now() + 10;
      if ((n < 0 && errno != EAGAIN && errno != EINTR) || q->off >= q->data.size() || (mask & WL_EVENT_ERROR)) q->self->endWrite(q);
      return 0;
    }, &w);
    if (!w.src) ::close(fd), writers.pop_back();
  }
  void endWrite(Writer* w) {
    wl_event_source_remove(w->src);
    ::close(w->fd);
    writers.remove_if([&](Writer& q) { return &q == w; });
  }

  // ---- clipboard: Wayland -> X11 -----------------------------------------------------------
  void answer(const xcb_selection_request_event_t& r, bool ok) {
    xcb_selection_notify_event_t n{};
    n.response_type = XCB_SELECTION_NOTIFY;
    n.time = r.time;
    n.requestor = r.requestor;
    n.selection = r.selection;
    n.target = r.target;
    n.property = ok ? r.property : xcb_atom_t(0);
    xcb_send_event(c, 0, r.requestor, 0, reinterpret_cast<char*>(&n));
    xcb_flush(c);
  }
  void selectionRequest(xcb_selection_request_event_t* e) {
    xcb_selection_request_event_t r = *e;
    if (!r.property) r.property = r.target;  // obsolete clients
    if (r.selection != atom[ACLIPBOARD] || !haveOffer) { answer(r, false); return; }
    auto offers = [&](const std::string& m) { return std::find(offered.begin(), offered.end(), m) != offered.end(); };
    std::string text = offers(kUtf8Mime) ? kUtf8Mime : offers("text/plain") ? "text/plain" : offers("UTF8_STRING") ? "UTF8_STRING" : "";
    if (r.target == atom[ATARGETS]) {
      std::vector<xcb_atom_t> t{atom[ATARGETS]};
      if (!text.empty()) t.push_back(atom[AUTF8_STRING]);
      std::vector<xcb_intern_atom_cookie_t> asked;
      for (auto& m : offered)
        if (m.find('/') != std::string::npos) asked.push_back(xcb_intern_atom(c, 0, uint16_t(m.size()), m.c_str()));
      for (auto q : asked)
        if (Reply a(xcb_intern_atom_reply(c, q, nullptr)); a) t.push_back(a->atom);
      xcb_change_property(c, XCB_PROP_MODE_REPLACE, r.requestor, r.property, XCB_ATOM_ATOM, 32, uint32_t(t.size()), t.data());
      answer(r, true);
      return;
    }
    std::string mime;
    if (r.target == atom[AUTF8_STRING] || r.target == atom[ATEXT] || r.target == XCB_ATOM_STRING) mime = text;
    else if (Reply n(xcb_get_atom_name_reply(c, xcb_get_atom_name(c, r.target), nullptr)); n) mime.assign(xcb_get_atom_name_name(n.r), size_t(xcb_get_atom_name_name_length(n.r)));
    int fd[2];
    if (mime.empty() || !offers(mime) || pipe2(fd, O_CLOEXEC)) { answer(r, false); return; }
    fcntl(fd[0], F_SETFL, O_NONBLOCK);
    if (!ev.sendClipboard(mime, fd[1])) { ::close(fd[0]); answer(r, false); return; }
    readers.push_back({this, fd[0], "", r, nullptr, now() + 10});
    auto& q = readers.back();
    q.src = wl_event_loop_add_fd(wl_display_get_event_loop(wl), fd[0], WL_EVENT_READABLE, [](int f, uint32_t, void* d) {
      auto* s = static_cast<Reader*>(d);
      char buf[65536];
      ssize_t n = read(f, buf, sizeof buf);
      if (n > 0) {
        s->data.append(buf, size_t(n)), s->deadline = now() + 10;
        if (s->data.size() > s->self->readLimit()) s->self->endRead(s, false);
      } else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
        s->self->endRead(s, n == 0);
      }
      return 0;
    }, &q);
    if (!q.src) { ::close(fd[0]); readers.pop_back(); answer(r, false); }
  }
  size_t readLimit() { return size_t(xcb_get_maximum_request_length(c)) * 4 - 64; }  // about 16 MB
  void endRead(Reader* s, bool ok) {
    if (ok) xcb_change_property(c, XCB_PROP_MODE_REPLACE, s->req.requestor, s->req.property, s->req.target, 8, uint32_t(s->data.size()), s->data.data());
    answer(s->req, ok);
    wl_event_source_remove(s->src);
    ::close(s->fd);
    readers.remove_if([&](Reader& q) { return &q == s; });
  }

  void expire() {
    double t = now();
    if (reading && t > readDeadline) inbound.clear(), finishRead();
    for (auto it = writers.begin(); it != writers.end();) { auto& w = *it++; if (t > w.deadline) endWrite(&w); }
    for (auto it = readers.begin(); it != readers.end();) { auto& r = *it++; if (t > r.deadline) endRead(&r, false); }
  }

  std::string display() const { return ":" + std::to_string(number); }
};

Xwm::Xwm() : p(new Impl) {}
Xwm::~Xwm() { shutdown(); }
void Xwm::shutdown() {
  if (p->client) wl_list_remove(&p->gone.l.link);
  p->teardown();
  for (auto* s : {p->listenSrc, p->retrySrc}) if (s) wl_event_source_remove(s);
  if (p->listenFd >= 0) ::close(p->listenFd);
  if (!p->sockPath.empty()) unlink(p->sockPath.c_str());
  if (!p->lockPath.empty()) unlink(p->lockPath.c_str());
  if (!p->auth.empty()) unlink(p->auth.c_str());
  p = std::make_unique<Impl>();
}

bool Xwm::init(wl_display* wl, int w, int h, XwmEvents ev, std::string* err) {
  p->wl = wl, p->W = w, p->H = h, p->ev = std::move(ev);
  if (!p->writeAuth(err) || !p->reserve(err)) return false;
  p->arm();
  return true;
}
std::string Xwm::display() const { return p->display(); }
const std::string& Xwm::authFile() const { return p->auth; }

void Xwm::poll() {
  if (p->readyFd >= 0) {
    char buf[32];
    ssize_t n = read(p->readyFd, buf, sizeof buf);
    if (n > 0) p->connect();
    if (n >= 0 || (errno != EAGAIN && errno != EINTR)) ::close(p->readyFd), p->readyFd = -1;
  }
  if (!p->c || xcb_connection_has_error(p->c)) return;  // the client-destroy listener cleans up
  while (xcb_generic_event_t* e = xcb_poll_for_event(p->c)) {
    p->handle(e);
    free(e);
  }
  p->expire();
  p->applyFocus();
  xcb_flush(p->c);
}

const XWin* Xwm::find(uint32_t w) const {
  auto it = p->wins.find(w);
  return it == p->wins.end() ? nullptr : &it->second;
}
bool Xwm::sameClient(uint32_t a, uint32_t b) const { return ((a ^ b) & ~p->idMask) == 0; }
void Xwm::focus(uint32_t w) {
  p->wantFocus = w;
  if (p->c && !xcb_connection_has_error(p->c)) p->applyFocus(), xcb_flush(p->c);
}
void Xwm::raise(uint32_t win) {
  auto it = p->wins.find(win);
  if (!p->c || it == p->wins.end() || !it->second.mapped) return;
  uint32_t above = XCB_STACK_MODE_ABOVE;
  xcb_configure_window(p->c, win, XCB_CONFIG_WINDOW_STACK_MODE, &above);
  xcb_flush(p->c);
}
void Xwm::close(uint32_t w) { p->close(w); }
void Xwm::offerClipboard(const std::vector<std::string>& m) {
  bool had = p->haveOffer;
  p->offered = m;
  p->haveOffer = !m.empty();
  if (!p->c) return;
  if (p->haveOffer || had) xcb_set_selection_owner(p->c, p->haveOffer ? p->wm : xcb_window_t(0), p->atom[ACLIPBOARD], XCB_CURRENT_TIME);
  xcb_flush(p->c);
}
void Xwm::requestClipboard(const std::string& mime, int fd) {
  if (!p->c) { ::close(fd); return; }
  xcb_atom_t t = p->atom[AUTF8_STRING];
  if (mime != kUtf8Mime && mime != "text/plain") {
    Reply r(xcb_intern_atom_reply(p->c, xcb_intern_atom(p->c, 0, uint16_t(mime.size()), mime.c_str()), nullptr));
    if (r) t = r->atom;
  }
  p->wants.push_back({t, fd});
  p->nextRead();
}

}  // namespace cabin
