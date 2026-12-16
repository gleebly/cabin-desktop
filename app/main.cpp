// Cabin: a desktop you walk around in. Ties together SDL (window and input), the
// renderer, the mode state machine, the coffee table and the nested compositor.
#include <SDL3/SDL.h>
#include <fcntl.h>
#include <pango/pangocairo.h>
#include <spawn.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <array>
#include <memory>
#include <set>
#include <sstream>

#include "bazaar.h"
#include "link.h"
#include "music.h"
#include "compositor.h"
#include "desktop.h"
#include "hostkeys.h"
#include "icons.h"
#include "modes.h"
#include "monitors.h"
#include "notify.h"
#include "render.h"
#include "room.h"
#include "scene.h"
#include "search.h"
#include "slots.h"
#include "tray.h"

using namespace cabin;
extern char** environ;

namespace {

constexpr float kLook = .0022f;  // radians per unit of mouse movement
constexpr float kFov = 1.1f, kFovSides = .7f;  // lower with monitors to the side: the same picture goes on there, and gets stretched if it is too wide
constexpr int kPerPage = kCols * kRows;

// USB HID usage (= SDL scancode) to evdev keycode; same table as Linux usbkbd.
constexpr uint8_t kHid[232] = {
    0,0,0,0,30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44,2,3,
    4,5,6,7,8,9,10,11,28,1,14,15,57,12,13,26,27,43,43,39,40,41,51,52,53,58,59,60,61,62,63,64,
    65,66,67,68,87,88,99,70,119,110,102,104,111,107,109,106,105,108,103,69,98,55,74,78,96,79,80,81,75,76,77,71,
    72,73,82,83,86,127,116,117,183,184,185,186,187,188,189,190,191,192,193,194,134,138,130,132,128,129,131,137,133,135,136,113,
    115,114,0,0,0,121,0,89,93,124,92,94,95,0,0,0,122,123,90,91,85,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    29,42,56,125,97,54,100,126};

enum class Hit { None, Tv, Case, Bay, Slot, Bazaar, Bench, Door, Tray, Sofa, Patio, Player, Record };
enum class Leave { None, Logout, Restart, Shutdown };
struct Target { Hit kind = Hit::None; int i = 0; float t = 0; };

struct Metrics {
  float cpu = 0, ram = 0, gpu = -1;
  unsigned long long idle0 = 0, total0 = 0;
  std::string gpuPath;
  std::deque<std::array<float, 3>> history;  // one a second
  Metrics() {
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator("/sys/class/drm", ec))
      if (auto p = e.path() / "device/gpu_busy_percent"; std::filesystem::exists(p, ec)) gpuPath = p;
  }
  void sample() {
    std::ifstream st("/proc/stat");
    std::string cpuTag;
    unsigned long long v[8] = {}, total = 0;
    st >> cpuTag;
    for (auto& x : v) { st >> x; total += x; }
    unsigned long long idle = v[3] + v[4];
    if (total > total0 && total0) cpu = 1.f - float(idle - idle0) / float(total - total0);
    idle0 = idle, total0 = total;
    std::ifstream mi("/proc/meminfo");
    double all = 1, avail = 1;
    for (std::string k, unit; mi >> k;) {
      double n;
      mi >> n;
      std::getline(mi, unit);
      if (k == "MemTotal:") all = n;
      if (k == "MemAvailable:") { avail = n; break; }
    }
    ram = float(1 - avail / all);
    if (int g; !gpuPath.empty() && std::ifstream(gpuPath) >> g) gpu = float(g) / 100;
    history.push_back({cpu, ram, gpu});
    if (history.size() > 90) history.pop_front();
  }
};

class Cabin {
 public:
  struct Options {
    int tvW = 0, tvH = 0, w = 1600, h = 900;  // tv 0x0: match the monitor
    bool fullscreen = false, bareF = false, sides = false;  // sides: as if there were monitors left and right
    std::string script;
  } opt;

  int run(const Options& o) {
    opt = o;
    modes = ModeMachine(opt.bareF);
    if (!init()) return 1;
    uint64_t last = SDL_GetTicksNS();
    while (!quit) {
      uint64_t now = SDL_GetTicksNS();
      float dt = std::min(.1f, float(now - last) / 1e9f);
      last = now;
      for (SDL_Event e; SDL_PollEvent(&e);) event(e);
      wl.dispatch();
      if (!opt.script.empty()) runScript();
      reap();
      update(dt);
      benchBegin();
      if (draw()) {
        for (auto& p : shots)
          if (!savePng(p, w, h)) fail("cannot write " + p);
        SDL_GL_SetSwapInterval(1);  // the middle monitor sets the pace
        SDL_GL_SwapWindow(win);
      }
      drawSides();
      benchEnd();
      shots.clear();
      // With nothing new to show, that pace has to be kept by the clock.
      if (uint64_t spent = SDL_GetTicksNS() - now, tick = uint64_t(pace * 1e9); !swapped && spent < tick) SDL_DelayNS(tick - spent);
    }
    shutdown();
    if (after == Leave::Restart) power("reboot");
    if (after == Leave::Shutdown) power("poweroff");
    return exitCode;
  }

 private:
  SDL_Window* win = nullptr;
  SDL_GLContext gl = nullptr;
  // The monitors left and right of it: more of the room, or an app put there.
  struct Side {
    SDL_Window* win = nullptr;
    SDL_DisplayID display = 0;
    int w = 0, h = 0;
    bool room = false;  // what it showed last
    WindowId app = 0;
  } side[2];
  int over = 0;  // the screen with the pointer: -1, 0 or 1
  float fov = kFov;
  double placeAt = 0, focusLost = 0, nextRaise = 0;
  // Drawing the room takes most of the GPU's time, so it is done at full rate only while the
  // view moves. See draw().
  double pace = 1 / 60., roomAt = -99, shownAt = -99;  // seconds per frame of the middle monitor; when the room and that monitor were last drawn
  double liveUntil = 0, stirUntil = 0;  // until when every frame counts: for the room, and for what lies over it
  bool swapped = false, roomNew = false;
  int roomCount = 0;  // pictures of the room, for tests
  Camera drawnFrom;
  WindowId drawnApp = 0;
  std::string drawnPrompt;
  void live() { liveUntil = now() + .25; }  // a little longer than needed: reflections and edges come from the frame before
  void stir() { stirUntil = now() + .1; }
  Compositor wl;
  Renderer r;
  ModeMachine modes;
  SlotTable table;
  HostKeys hostKeys;
  IconIndex icons;
  SDL_Cursor* appCursor = nullptr;
  uint32_t cursorSerial = 0;
  bool cursorShown = true, wasLocked = false;
  std::vector<DesktopApp> apps;
  std::vector<std::string> iconOf;  // parallel to apps
  std::vector<int> bays[kShelves];
  int page[kShelves] = {};
  Metrics metrics;
  Renderer::Tex panel, idle;
  double nextSample = 0;
  std::string root;
  struct Toast { std::string text; double until; bool always; };  // always: also over a fullscreen app
  std::deque<Toast> toasts;

  // As the login session we own power, volume and system services. A private bus
  // means a test or a nested run, which must never act on the real machine.
  const bool session = getenv("CABIN_SESSION"), privateBus = getenv("CABIN_PRIVATE_BUS");
  Notifier notifier;
  Tray tray;
  struct TrayTex { uint32_t serial = 0; Renderer::Tex tex; };
  std::map<std::string, TrayTex> trayTex;
  std::string shelfStamp;
  bool awake = true, superAlone = false;

  struct Found { std::string label; int score; std::function<void()> act; };
  struct { bool open = false; std::string query; std::vector<Found> found; int sel = 0; } search;
  Bazaar bazaar;
  Music music;
  struct { int fd = -1; std::string text; double until = 0; std::function<void(const std::string&)> done; } pasting;
  Renderer::Tex cardDrawn;  // the search box or menu on screen, and where
  float cardX = 0, cardY = 0;
  bool panelOpen() const { return search.open || !menu.items.empty() || bazaar.isOpen() || music.isOpen(); }  // something wants the keys and the pointer
  bool appInput() const { return modes.appHasInput() && !panelOpen(); }

  // On the sofa. Moving there and back takes a moment.
  bool seated = false;
  bool patioOpen = false;
  float slid = 0;  // how far the patio door is open
  struct { V3 from, to; float yaw = 0, pitch = 0, t = 1; } glide;
  std::vector<pid_t> helpers;       // password prompt agent
  std::vector<WindowId> sysWins;    // its windows, shown on the TV above any app
  struct Item { std::string label; std::function<void()> act; };
  struct { std::string title; std::vector<Item> items; int sel = 0; } menu;
  Leave leaving = Leave::None, refused = Leave::None, after = Leave::None;
  double leaveBy = 0;
  Renderer::Tex clock, graph, facts;
  KeeperIdle idler;
  Scene scene;
  Mesh moving;
  size_t movingKey = 0;
  int stocked = 0;
  float lift = 0, hour = -1;  // of the case looked at; fixed time of day if >= 0
  Target lifted;
  uint32_t carrying = 0;  // the case being moved to another place, by AppCase::id
  std::string clockText;
  int w = 0, h = 0;
  Camera body{{-3.9f, 1.65f, 3.5f}, .48f, -.05f};
  bool held[SDL_SCANCODE_COUNT] = {};
  bool captured = true, quit = false;
  float mx = 0, my = 0;
  SDL_FPoint lastAt{-1, -1};  // pointer position while it is not locked
  double lastMove = 0;
  Target look;
  int exitCode = 0;

  static double now() { return double(SDL_GetTicksNS()) / 1e9; }
  static uint32_t ms() { return uint32_t(SDL_GetTicks()); }
  void say(const std::string& s, double secs = 4, bool always = false) {
    std::erase_if(toasts, [&](auto& t) { return t.text == s; });
    toasts.push_back({s, now() + secs, always});
    stir();
    if (toasts.size() > 4) toasts.pop_front();
    std::fprintf(stderr, "cabin: %s\n", s.c_str());
  }
  // What the TV shows and where input goes.
  WindowId shown() const { return sysWins.empty() ? table.activeWindow() : sysWins.back(); }
  WindowId shownOn(int screen) const { return screen ? table.windowOn(screen) : shown(); }
  WindowId typing() const { return sysWins.empty() ? table.windowOn(table.at) : sysWins.back(); }
  void fail(const std::string& s) {
    std::fprintf(stderr, "cabin: FAILED: %s\n", s.c_str());
    exitCode = 1;
    quit = true;
  }

  // The monitor for the room: the primary one, or the middle one if nobody says which that is.
  static SDL_DisplayID homeDisplay() {
    int n = 0, x = 0, y = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&n);
    std::vector<std::pair<SDL_Rect, SDL_DisplayID>> all;
    for (int i = 0; i < n; ++i)
      if (SDL_Rect b; SDL_GetDisplayBounds(ids[i], &b)) all.push_back({b, ids[i]});
    SDL_free(ids);
    if (all.empty()) return SDL_GetPrimaryDisplay();
    if (!strcmp(SDL_GetCurrentVideoDriver(), "wayland") && primaryMonitor(&x, &y))
      for (auto& [b, id] : all)
        if (b.x == x && b.y == y) return id;
    std::sort(all.begin(), all.end(), [](auto& a, auto& b) { return a.first.x < b.first.x; });
    return all[(all.size() - 1) / 2].second;
  }

  // Opens a window on the monitors next to the room's, at the start and whenever monitors
  // come or go. A third one to a side stays black.
  void placeSides() {
    placeAt = 0;
    SDL_DisplayID want[2] = {};
    if (opt.sides) want[0] = want[1] = SDL_GetPrimaryDisplay();
    else if (session && opt.fullscreen) {
      SDL_DisplayID home = homeDisplay();
      if (SDL_GetDisplayForWindow(win) != home) SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED_DISPLAY(home), SDL_WINDOWPOS_CENTERED_DISPLAY(home)), SDL_SyncWindow(win);
      SDL_Rect m, b, best[2];
      SDL_GetDisplayBounds(home, &m);
      int n = 0;
      SDL_DisplayID* ids = SDL_GetDisplays(&n);
      for (int i = 0; i < n; ++i) {
        if (ids[i] == home || !SDL_GetDisplayBounds(ids[i], &b) || b.y >= m.y + m.h || b.y + b.h <= m.y) continue;
        int k = b.x + b.w <= m.x ? 0 : b.x >= m.x + m.w ? 1 : -1;
        if (k >= 0 && (!want[k] || (k ? b.x < best[1].x : b.x > best[0].x))) want[k] = ids[i], best[k] = b;
      }
      SDL_free(ids);
    }
    bool opened = false;
    for (int k = 0; k < 2; ++k) {
      Side& s = side[k];
      if (s.display == want[k]) continue;
      if (s.win) SDL_GL_MakeCurrent(win, gl), SDL_DestroyWindow(s.win);
      s = {};
      if (want[k]) s.win = openWindow(k ? "Cabin, right" : "Cabin, left", want[k]), s.display = want[k], opened = true;
      if (s.win) SDL_SetWindowKeyboardGrab(s.win, modes.mode() != Mode::Walk);
    }
    SDL_GL_MakeCurrent(win, gl);
    if (opened && !opt.sides) SDL_RaiseWindow(win);
    if (auto* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win)); m && m->refresh_rate > 0) pace = 1 / std::clamp(double(m->refresh_rate), 30., 500.);
    over = 0, lastAt = {-1, -1};
    table.setSides({side[0].win != nullptr, side[1].win != nullptr});
    fov = side[0].win || side[1].win ? kFovSides : kFov;
  }
  SDL_Window* openWindow(const char* title, SDL_DisplayID on) {
    SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetStringProperty(p, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, opt.w);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, opt.h);
    for (auto* b : {SDL_PROP_WINDOW_CREATE_OPENGL_BOOLEAN, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN})
      SDL_SetBooleanProperty(p, b, true);
    if (opt.fullscreen) {
      SDL_SetBooleanProperty(p, SDL_PROP_WINDOW_CREATE_FULLSCREEN_BOOLEAN, true);
      for (auto* at : {SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_PROP_WINDOW_CREATE_Y_NUMBER}) SDL_SetNumberProperty(p, at, SDL_WINDOWPOS_CENTERED_DISPLAY(on));
    }
    SDL_Window* made = SDL_CreateWindowWithProperties(p);
    SDL_DestroyProperties(p);
    return made;
  }
  SDL_Window* windowOn(int screen) const { return screen ? side[screen > 0].win : win; }
  std::pair<int, int> pixels(int screen) const { return screen ? std::pair{side[screen > 0].w, side[screen > 0].h} : std::pair{w, h}; }
  int screenOf(SDL_WindowID id) const {
    for (int k : {-1, 1}) if (windowOn(k) && SDL_GetWindowID(windowOn(k)) == id) return k;
    return 0;
  }
  // The one of our windows with the host's keyboard.
  SDL_Window* front() const {
    SDL_Window* f = SDL_GetKeyboardFocus();
    return f && (f == side[0].win || f == side[1].win) ? f : win;
  }

  bool init() {
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");  // DMA-BUF import needs EGL, not GLX
    SDL_SetHint(SDL_HINT_APP_ID, "cabin-desktop");
    if (session) SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");  // the first click on another monitor counts
    if (!SDL_Init(SDL_INIT_VIDEO)) { fail(SDL_GetError()); return false; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    win = openWindow("Cabin", homeDisplay());
    gl = win ? SDL_GL_CreateContext(win) : nullptr;
    if (!gl) { fail(SDL_GetError()); return false; }
    SDL_GL_SetSwapInterval(1);
    placeSides();
    std::fprintf(stderr, "cabin: GPU %s\n", glGetString(GL_RENDERER));

    std::error_code ec;
    root = std::filesystem::canonical("/proc/self/exe", ec).parent_path().parent_path();
    std::string err;
    if (!opt.tvW) SDL_GetWindowSizeInPixels(win, &opt.tvW, &opt.tvH);
    if (session && opt.fullscreen) SDL_SyncWindow(win), SDL_GetWindowSizeInPixels(win, &opt.tvW, &opt.tvH);
    int refresh = 60000;
    if (auto* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win)); m && m->refresh_rate > 0) refresh = int(m->refresh_rate * 1000);
    CompositorEvents ev;
    bazaar.script = root + "/scripts/bazaar.sh";
    bazaar.say = [this](auto& t) { say(t, 8, true); };
    bazaar.iconOf = [this](auto& n) {
      for (auto& a : apps)  // ours, if it is installed: "org.kde.ark.desktop" or "Alacritty.desktop"
        if (std::string d = "." + lower(a.id); d.ends_with("." + lower(n) + ".desktop"))
          if (auto p = icons.find(a.icon); !p.empty()) return p;
      return icons.ofPackage(n);
    };
    bazaar.start = [this](auto& id) {
      for (auto& a : apps)
        if (a.id == id) { launchApp(a), goToTv(); return; }
      say("It will be on the shelf in a moment");
    };
    music.script = root + "/scripts/music.sh";
    music.say = [this](auto& t) {
      bool title = t.starts_with("♪");  // one at a time, and not over the panel, which shows it
      if (title) std::erase_if(toasts, [](auto& x) { return x.text.starts_with("♪"); });
      if (!title || !music.isOpen()) say(t, 4);
    };
    music.get = [this](auto& program) { bazaar.open(program); };
    music.copied = [this] { readClipboard([this](auto& t) { music.offer(t); }); };
    music.init();
    ev.mapped = [this](WindowId id, pid_t pid) { onMapped(id, pid); };
    ev.unmapped = [this](WindowId id) { onUnmapped(id); };
    hostKeys.init(static_cast<wl_display*>(SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr)));
    Mesh room;
    buildRoom(room);
    std::string gpu = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* q = getenv("CABIN_SIMPLE");
    scene.simple = q ? *q == '1' : gpu.find("llvmpipe") != std::string::npos || gpu.find("softpipe") != std::string::npos;
    if (const char* t = getenv("CABIN_HOUR")) hour = std::clamp(float(atof(t)), 0.f, 24.f);
    if (!r.init(&err) || !scene.init(room, &err) || !wl.init(opt.tvW, opt.tvH, refresh, hostKeys.keymap, ev, &err)) { fail(err); return false; }
    std::fprintf(stderr, "cabin: WAYLAND_DISPLAY=%s DISPLAY=%s, dmabuf %s, keyboard layout %s\n", wl.socketName().c_str(), wl.x11Display().c_str(),
                 wl.dmabufSupported() ? "on" : "off (software copies)", hostKeys.keymap.empty() ? "from XKB_DEFAULT_*" : "from the host");

    if (session || privateBus) {  // nested without run.sh, the bus belongs to the host desktop
      std::string vars = " WAYLAND_DISPLAY=" + wl.socketName() + " DISPLAY=" + wl.x11Display() + " XAUTHORITY='" + wl.x11Auth() + "' XDG_CURRENT_DESKTOP=Cabin XDG_SESSION_TYPE=wayland";
      // Portals and other services start only once they can find the TV. KWallet waits from
      // the login on to hear where that is; until then no app can read its saved passwords.
      helper({"sh", "-c", privateBus ? "dbus-update-activation-environment" + vars
                                     : "dbus-update-activation-environment --systemd" + vars + "; [ -x /usr/lib/pam_kwallet_init ] && /usr/lib/pam_kwallet_init; systemctl --user start cabin-session.target"});
      tray.init();
      tray.onMenu = [this](const TrayItem& t, std::vector<TrayMenuEntry> es) {
        std::vector<Item> m;
        for (auto& e : es)
          if (m.size() < 14) m.push_back({e.label, [this, o = t.owner, p = t.menu, id = e.id] { tray.pickMenu(o, p, id); }});
        openMenu(t.name(), m);
      };
      if (!notifier.init([this](const std::string& t, double s) { say(t, s, true); })) say("Another program is handling notifications");
      const char* custom = getenv("CABIN_AUTH_AGENT");
      for (const char* a : {custom ? custom : "", "/usr/lib/polkit-kde-authentication-agent-1", "/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1", "/usr/bin/lxqt-policykit-agent"})
        if (*a && session && (a == custom || !privateBus) && !access(a, X_OK)) { helpers.push_back(helper({a})); break; }
    }
    stockShelf();
    paintClock();
    metrics.sample(), paintPanel();
    if (opt.script.empty()) say("Look with the mouse or arrow keys, walk with WASD. Tap Super to find apps" + std::string(session ? ", lock or log out" : ""), 15);
    if (!opt.script.empty()) {
      std::ifstream f(opt.script);
      if (!f) { fail("cannot open script " + opt.script); return false; }
      for (std::string l; std::getline(f, l);) if (!l.empty() && l[0] != '#') script.push_back(l);
    }
    return true;
  }

  void stockShelf() {
    shelfStamp = desktopDirsStamp();
    apps = scanDesktopApps();
    iconOf.clear();
    for (auto& b : bays) b.clear();
    for (size_t i = 0; i < apps.size(); ++i) bays[apps[i].shelf].push_back(int(i)), iconOf.push_back(icons.find(apps[i].icon));
    for (int b = 0; b < kShelves; ++b) page[b] = std::min(page[b], std::max(0, (int(bays[b].size()) - 1) / kPerPage));
    look = {}, ++stocked;
  }
  void checkShelf() {  // apps installed or removed while we run, by the Bazaar or anything else
    if (desktopDirsStamp() == shelfStamp) return;
    std::set<std::string> had;
    for (auto& a : apps) had.insert(a.id);
    icons.refresh();
    stockShelf();
    if (search.open) runSearch();
    std::string fresh;
    int n = 0;
    for (auto& a : apps) if (!had.count(a.id) && ++n <= 3) fresh += (n > 1 ? ", " : "") + a.name;
    if (n) say("New on the shelf: " + fresh + (n > 3 ? " and more" : ""), 6, true);
  }

  // ---- processes ------------------------------------------------------------
  pid_t spawn(const AppCase& c) {
    std::vector<std::string> env;
    for (char** e = environ; *e; ++e) {
      std::string s = *e, k = s.substr(0, s.find('='));
      bool drop = false;
      for (auto* d : {"WAYLAND_DISPLAY", "DISPLAY", "XAUTHORITY", "XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP", "GDK_BACKEND", "QT_QPA_PLATFORM", "SDL_VIDEODRIVER",
                      "SDL_VIDEO_DRIVER", "MOZ_ENABLE_WAYLAND", "ELECTRON_OZONE_PLATFORM_HINT", "XDG_ACTIVATION_TOKEN", "DESKTOP_STARTUP_ID", "WAYLAND_SOCKET"})
        drop |= k == d;
      if (!drop) env.push_back(s);
    }
    // SDL and GTK choose for themselves: forcing Wayland breaks X11-only games that bundle them.
    for (auto* s : {"XDG_SESSION_TYPE=wayland", "XDG_CURRENT_DESKTOP=Cabin", "QT_QPA_PLATFORM=wayland;xcb", "MOZ_ENABLE_WAYLAND=1", "ELECTRON_OZONE_PLATFORM_HINT=auto"})
      env.push_back(s);
    env.push_back("WAYLAND_DISPLAY=" + wl.socketName());
    if (auto d = wl.x11Display(); !d.empty()) env.push_back("DISPLAY=" + d), env.push_back("XAUTHORITY=" + wl.x11Auth());
    std::vector<char*> ep, ap;
    for (auto& s : env) ep.push_back(s.data());
    ep.push_back(nullptr);
    auto argv = c.argv;
    for (auto& s : argv) ap.push_back(s.data());
    ap.push_back(nullptr);

    posix_spawnattr_t at;
    posix_spawn_file_actions_t fa;
    posix_spawnattr_init(&at);
    posix_spawn_file_actions_init(&fa);
    sigset_t none, def;
    sigemptyset(&none);
    sigemptyset(&def);
    for (int s : {SIGINT, SIGTERM, SIGPIPE, SIGCHLD}) sigaddset(&def, s);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setsigdefault(&at, &def);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    if (!c.dir.empty()) posix_spawn_file_actions_addchdir_np(&fa, c.dir.c_str());
    pid_t pid = 0;
    int e = posix_spawnp(&pid, ap[0], &fa, &at, ap.data(), ep.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    if (e) {
      say("Could not start " + c.name + ": " + strerror(e));
      return -1;
    }
    return pid;
  }

  pid_t helper(std::vector<std::string> argv) {  // background program without a slot
    AppCase c;
    c.name = argv[0];
    c.argv = std::move(argv);
    return spawn(c);
  }

  void freeSlot(int i) {
    table.remove(i);
    if (!table.anyShown() && sysWins.empty()) modes.leave();
  }

  void launch(std::string name, std::vector<std::string> argv, std::string dir = "", std::string icon = "") {
    if (argv.empty()) { say("Cannot run " + name + ": bad Exec line"); return; }
    AppCase c;
    c.name = name;
    c.argv = std::move(argv);
    c.dir = std::move(dir);
    c.icon = icons.find(icon);
    pid_t pid = spawn(c);
    if (pid <= 0) return;
    c.pid = pid;
    int i = table.place(std::move(c));
    if (i < 0) { kill(pid, SIGTERM), say("That is too many apps. Close some first"); return; }
    table.show(i);
    say("Starting " + name + (i < SlotTable::kPile ? " on " + SlotTable::label(i) : ", on top of the pile (0)"));
  }
  void launchInTerminal(const std::string& name, std::vector<std::string> cmd, const std::string& dir = "", const std::string& icon = "utilities-terminal") {
    const char* pref = getenv("CABIN_TERMINAL");
    for (std::string t : {pref ? pref : "", "kitty", "foot", "alacritty", "konsole"}) {
      if (t.empty() || findProgram(t).empty()) continue;
      std::vector<std::string> a{t};
      if (!cmd.empty() && t != "kitty" && t != "foot") a.push_back("-e");
      a.insert(a.end(), cmd.begin(), cmd.end());
      launch(name, a, dir, icon);
      return;
    }
    say("No terminal found; set CABIN_TERMINAL");
  }
  void launchApp(const DesktopApp& a) {
    uint32_t before = table.lastId;
    runApp(a);
    for (auto& s : table.slots)  // its case flies from the shelf to the table
      if (s && s->id > before)
        for (int b = 0; b < kShelves; ++b)
          for (int n = 0; n < kPerPage && page[b] * kPerPage + n < int(bays[b].size()); ++n)
            if (apps[size_t(bays[b][page[b] * kPerPage + n])].id == a.id) s->flight = {casePos(b, n) + V3{.09f, 0, 0}, now()};
  }
  void runApp(const DesktopApp& a) {
    auto argv = execToArgv(a);
    if (a.terminal && !argv.empty()) launchInTerminal(a.name, argv, a.path, a.icon);
    else launch(a.name, argv, a.path, a.icon);
  }

  static bool descends(pid_t pid, pid_t ancestor) {
    for (int guard = 0; pid > 1 && guard < 64; ++guard) {
      if (pid == ancestor) return true;
      std::ifstream f("/proc/" + std::to_string(pid) + "/stat");
      std::string s;
      std::getline(f, s);
      auto p = s.rfind(')');  // the name may itself contain spaces and parentheses
      if (p == std::string::npos) return false;
      char state;
      int pp = 0;
      std::istringstream(s.substr(p + 1)) >> state >> pp;
      pid = pp;
    }
    return false;
  }

  void onMapped(WindowId id, pid_t pid) {
    for (pid_t p : helpers)
      if (p > 0 && descends(pid, p)) {  // a password prompt cannot wait for a free slot
        sysWins.push_back(id);
        if (modes.mode() == Mode::Walk) say("The TV is asking for your password", 8);
        return;
      }
    int i = table.find([&](const AppCase& c) { return !c.window && c.pid > 0 && descends(pid, c.pid); });
    if (i >= 0) { table.slots[i]->window = id; table.slots[i]->goneAt = -1; return; }
    WindowInfo info;
    wl.info(id, &info);
    AppCase c;  // a second window, or an app that detached from its launcher
    c.name = !info.title.empty() ? info.title : !info.appId.empty() ? info.appId : "Window";
    c.pid = pid;
    c.window = id;
    for (auto& s : table.slots)  // same app, same cover
      if (s && s->pid > 0 && descends(pid, s->pid)) c.icon = s->icon;
    std::string cls = info.appId;
    if (c.icon.empty()) c.icon = icons.find(cls);
    std::transform(cls.begin(), cls.end(), cls.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    if (c.icon.empty()) c.icon = icons.find(cls);
    if (table.place(c) < 0) wl.close(id), say("That is too many windows. Close some first");
  }
  void onUnmapped(WindowId id) {
    if (std::erase(sysWins, id)) {
      if (!shown() && !table.anyShown()) modes.leave();
      return;
    }
    int i = table.find([&](const AppCase& c) { return c.window == id; });
    if (i < 0) return;
    table.slots[i]->window = 0, table.slots[i]->goneAt = now();  // reap() waits a moment: games often open another
  }
  void reap() {
    int status;
    for (pid_t p; (p = waitpid(-1, &status, WNOHANG)) > 0;) {
      bazaar.exited(p, status), music.exited(p);
      for (auto& s : table.slots) if (s && s->pid == p) s->exitedAt = now();
    }
    for (int i = 0; i < SlotTable::kSlots; ++i) {
      auto& s = table.slots[i];
      // Its last window closed: free the slot unless another one opens right away.
      if (s && !s->window && s->goneAt >= 0 && (s->exitedAt >= 0 || now() - s->goneAt > .7 || (s->pid > 0 && kill(s->pid, 0)))) {
        freeSlot(i);
        continue;
      }
      if (s && !s->window && s->exitedAt >= 0 && now() - s->exitedAt > 3) {  // grace for forking launchers
        say(s->name + " exited without opening a window");
        freeSlot(i);
      }
    }
  }

  // ---- input -------------------------------------------------------------------
  void event(const SDL_Event& e) {
    if (e.type != SDL_EVENT_MOUSE_MOTION || panelOpen()) stir();
    if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST) side[0].app = side[1].app = 0;  // may need drawing again
    switch (e.type) {
      case SDL_EVENT_QUIT: quit = true; break;
      case SDL_EVENT_WINDOW_FOCUS_LOST:
        std::fill(std::begin(held), std::end(held), false);
        focusLost = now();  // perhaps only to another monitor of ours
        break;
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED: quit |= e.window.windowID == SDL_GetWindowID(win); break;
      case SDL_EVENT_DISPLAY_ADDED:
      case SDL_EVENT_DISPLAY_REMOVED:
      case SDL_EVENT_DISPLAY_MOVED:
        if (session && opt.fullscreen) placeAt = now() + 1;  // once they have settled
        break;
      case SDL_EVENT_KEY_DOWN:
      case SDL_EVENT_KEY_UP:
        if (!e.key.repeat || search.open || bazaar.isOpen() || music.isOpen()) key(e.key.scancode, e.key.down);  // clients do their own repeat
        break;
      case SDL_EVENT_MOUSE_MOTION: {
        int on = screenOf(e.motion.windowID);
        SDL_Window* sw = windowOn(on);
        bool entered = on != over && !wl.dragging();
        if (entered) over = on, lastAt = {-1, -1};
        auto [pw, ph] = pixels(on);
        float dx = e.motion.xrel, dy = e.motion.yrel, d = SDL_GetWindowPixelDensity(sw), ww = float(pw), wh = float(ph);
        bool locked = SDL_GetWindowRelativeMouseMode(sw);
        if (locked) lastAt = {-1, -1};
        else {
          dx = lastAt.x < 0 ? 0 : e.motion.x - lastAt.x, dy = lastAt.x < 0 ? 0 : e.motion.y - lastAt.y;
          lastAt = {e.motion.x, e.motion.y};
        }
        if (!dx && !dy && !entered) break;  // some compositors repeat the position
        // Gone and back somewhere else, such as outside a virtual machine's window: that
        // is like lifting a mouse, and the view stays where it was.
        bool lifted = !locked && now() - lastMove > .2 && std::hypot(dx * d / ww, dy * d / wh) > .05f;
        lastMove = now();
        if (panelOpen()) {
          if (over) hover(-1e4f, -1e4f);  // panels are on the middle monitor
          else hover(e.motion.x * d, e.motion.y * d);
        } else if (modes.mode() == Mode::Walk) {
          if (!captured || lifted) break;
          if (locked || !hostKeys.positionsOnly()) turn(dx * kLook, -dy * kLook);
          else steerBy(dx * d / ww, dy * d / wh, e.motion.y * d / wh);
        } else {
          if (appInput() && (dx || dy)) wl.pointerRelative(dx, dy, ms());
          if (appInput() && wl.pointerLocked()) break;
          if (wl.dragging()) carry(on, e.motion.x, e.motion.y);  // a held button keeps reporting to the window it began in
          else pointer(e.motion.x * d, e.motion.y * d);
        }
        break;
      }
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_UP: button(e.button.button, e.button.down); break;
      case SDL_EVENT_MOUSE_WHEEL: wheel(e.wheel.x, -e.wheel.y, e.wheel.integer_x, -e.wheel.integer_y); break;
      default: break;
    }
  }
  // A pointer that only has positions (a virtual machine's tablet) cannot be held in
  // place, so the screen itself is the range: from side to side is a bit more than all
  // the way round, from top to bottom is ceiling to floor.
  void steerBy(float dx, float dy, float y) {
    turn(dx * 7, -dy * 2.9f);
    float level = std::clamp((.5f - y) * 2.9f, -1.45f, 1.45f);  // where this height belongs; get there while moving
    body.pitch += (level - body.pitch) * std::min(1.f, std::hypot(dx, dy) * 3);
  }
  // A game that takes the pointer needs endless movement, so for it a pointer resting at
  // the edge keeps going. Not forever: it may have left for another window or machine.
  void edgeTurn(float dt) {
    if (!hostKeys.positionsOnly() || lastAt.x < 0 || SDL_GetKeyboardFocus() != front() || now() - lastMove > 4) return;
    int ww, wh;
    SDL_GetWindowSize(windowOn(over), &ww, &wh);
    auto push = [](float p, float size) {
      float m = size * .07f;
      return p < m ? (p - m) / m : p > size - m ? (p - size + m) / m : 0.f;
    };
    float px = push(lastAt.x, float(ww)), py = push(lastAt.y, float(wh));
    if (!px && !py) return;
    wl.pointerRelative(px * 1000 * dt, py * 550 * dt, ms());
  }
  void turn(float dy, float dp) {
    body.yaw += dy;
    body.pitch = std::clamp(body.pitch + dp, -1.45f, 1.45f);
  }

  void key(SDL_Scancode sc, bool down) {
    held[sc] = down;
    uint32_t ev = sc < 232 ? kHid[sc] : 0;
    bool super = sc == SDL_SCANCODE_LGUI || sc == SDL_SCANCODE_RGUI;
    if (super && !down && superAlone) toggleSearch();
    superAlone = super && down;
    if (super) return;  // reserved for the desktop
    if (!down) {
      if (ev) wl.key(ev, false, ms());  // ignored unless the client saw the press
      return;
    }
    if (systemKey(sc)) return;
    if ((sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_RIGHT) && (held[SDL_SCANCODE_LGUI] || held[SDL_SCANCODE_RGUI]) && (side[0].win || side[1].win)) {
      held[sc] = false;  // not for looking around
      if (!panelOpen()) moveApp(sc == SDL_SCANCODE_LEFT ? -1 : 1);
      return;
    }
    if (panelOpen() && (held[SDL_SCANCODE_LCTRL] || held[SDL_SCANCODE_RCTRL]) && SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false) == SDLK_V) {
      readClipboard([this](auto& t) { pasteInto(t); });
      return;
    }
    if (!menu.items.empty()) { menuKey(sc); return; }
    if (search.open) { searchKey(sc); return; }
    if (bazaar.isOpen()) { bazaar.key(sc, typed(sc)); syncFocus(); return; }
    if (music.isOpen()) { music.key(sc, typed(sc)); syncFocus(); return; }
    if (seated && modes.mode() == Mode::Walk && (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_W || sc == SDL_SCANCODE_A || sc == SDL_SCANCODE_S || sc == SDL_SCANCODE_D)) { standUp(); return; }
    KeyPress k;
    k.ctrl = held[SDL_SCANCODE_LCTRL] || held[SDL_SCANCODE_RCTRL];
    k.super = held[SDL_SCANCODE_LGUI] || held[SDL_SCANCODE_RGUI];
    // Letters by layout, so E and F stay E and F on AZERTY or Dvorak.
    SDL_Keycode kc = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    if (kc == SDLK_E) k.key = Key::E;
    else if (kc == SDLK_F) k.key = Key::F;
    else if (sc == SDL_SCANCODE_ESCAPE) k.key = Key::Escape;
    else if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_0) k.key = Key::Digit, k.digit = sc - SDL_SCANCODE_1 + 1;
    Mode before = modes.mode();
    if (k.key == Key::Digit && (held[SDL_SCANCODE_LSHIFT] || held[SDL_SCANCODE_RSHIFT]) && (k.ctrl || before == Mode::Walk)) {  // put the app there
      moveCase(before == Mode::Walk && look.kind == Hit::Slot ? look.i : table.typing(), k.digit - 1);
      return;
    }
    syncFocus();  // a window may have appeared since the last frame
    switch (modes.press(k, look.kind == Hit::Tv)) {
      case Verdict::App: if (ev) wl.key(ev, true, ms()); break;
      case Verdict::Slot: showPlace(k.digit - 1); break;
      case Verdict::Consumed: break;
      case Verdict::World:
        if (k.key == Key::E) interact();
        else if (k.key == Key::Digit) {
          if (!showPlace(k.digit - 1)) say(k.digit > SlotTable::kPlaces ? "The pile is empty. Apps go there when places 1 to 9 are taken" : "Nothing on " + SlotTable::label(k.digit - 1) + " yet", 2.5);
          else if (!k.ctrl) goToTv();
        }
        else if (k.key == Key::Escape && !k.ctrl && !session) captured = !captured;  // a login session has nowhere else to go
        else if (kc == SDLK_SLASH) toggleSearch();
        else if (sc == SDL_SCANCODE_X && look.kind == Hit::Tray) tray.openMenu(size_t(look.i));
        else if (sc == SDL_SCANCODE_X && look.kind == Hit::Slot && !carrying) closeSlot(look.i);
        else if (kc == SDLK_X && look.kind == Hit::Player) music.toggle();
        else if (kc == SDLK_N && (look.kind == Hit::Player || look.kind == Hit::Record)) music.skip(1);
        else if (kc == SDLK_X && look.kind == Hit::Record && look.i < int(music.records().size()))
          openMenu("Take " + Music::brief(music.records()[size_t(look.i)].title, 30) + " off the wall?",
                   {{"Keep it", nullptr}, {"Remove it", [this, id = music.records()[size_t(look.i)].id] {
                      for (size_t k = 0; k < music.records().size(); ++k) if (music.records()[k].id == id) { music.remove(k); break; }
                    }}});
        else if (kc == SDLK_M) carrying = !carrying && look.kind == Hit::Slot && table.slots[look.i] ? table.slots[look.i]->id : 0;
        break;
    }
    if (before == Mode::Walk && modes.mode() != Mode::Walk) {
      if (look.kind == Hit::Tv && table.active >= 0) table.at = 0;
      std::erase_if(toasts, [](auto& t) { return !t.always; });  // keep the app's picture clear
      over = 0;
      SDL_WarpMouseInWindow(win, float(w) / 2 / SDL_GetWindowPixelDensity(win), float(h) / 2 / SDL_GetWindowPixelDensity(win));
      mx = float(w) / 2, my = float(h) / 2;
    }
    syncFocus();
  }

  bool showPlace(int i) { return i < SlotTable::kPile ? table.show(i) : table.showPile(); }
  int carried() const { return carrying ? table.find([&](auto& c) { return c.id == carrying; }) : -1; }
  // To another place on the table. What was there goes to where this came from.
  void moveCase(int i, int to) {
    if (i < 0 || !table.slots[i]) { say("No app to move"); return; }
    std::string name = table.slots[i]->name, other = to < SlotTable::kPile && to != i && table.slots[to] ? table.slots[to]->name : "";
    table.put(i, to);
    say(to >= SlotTable::kPile ? name + " is on the pile (0)" : other.empty() ? name + " is on " + SlotTable::label(to) : name + " and " + other + " swapped places", 2.5, true);
  }
  void pileMenu() {
    std::vector<Item> m;
    for (int i = SlotTable::kPile; i < SlotTable::kPile + std::min(table.piled(), 14); ++i)
      m.push_back({table.slots[i]->name, [this, id = table.slots[i]->id] {
                     int k = table.find([&](auto& c) { return c.id == id; });
                     if (k >= 0) table.put(k, SlotTable::kPile), table.show(SlotTable::kPile), goToTv();
                   }});
    openMenu("On the pile", m);
  }

  // Super+Left and Super+Right: the app in use goes one monitor over, the keyboard with it.
  void moveApp(int dir) {
    int i = modes.mode() == Mode::Walk && look.kind == Hit::Slot ? look.i : table.typing();
    if (i < 0 || !table.slots[i]) { say("No app to move"); return; }
    table.show(i);
    if (!table.move(dir)) return;
    const char* where[] = {"on the left monitor", "on the TV", "on the right monitor"};
    say(table.slots[i]->name + " is " + where[table.at + 1], 2.5, true);
    syncFocus();
  }

  // ---- type to find --------------------------------------------------------------
  void toggleSearch() {
    if (!menu.items.empty()) { menu.items.clear(); return; }
    bazaar.close(), music.close();
    search.open = !search.open;
    search.query.clear();
    if (search.open) std::fill(std::begin(held), std::end(held), false), runSearch();
    syncFocus();
  }
  void runSearch() {
    auto& f = search.found;
    f.clear();
    search.sel = 0;
    auto add = [&](const std::string& label, const std::string& name, const std::string& comment, int bonus, std::function<void()> act) {
      if (int s = matchScore(search.query, name, comment)) f.push_back({label, s + bonus, std::move(act)});
    };
    for (int i = 0; i < SlotTable::kSlots; ++i)  // running apps first
      if (table.slots[i]) {
        WindowInfo w;
        wl.info(table.slots[i]->window, &w);
        add("Switch to " + table.slots[i]->name, table.slots[i]->name, w.title, 8, [this, i] { table.show(i); goToTv(); });
      }
    for (size_t i = 0; i < tray.items().size(); ++i) {
      auto& t = tray.items()[i];
      add(t.name() + "  (in the tray)", t.name(), "", 5, [this, i] { tray.activate(i); });
    }
    if (!search.query.empty()) {
      for (auto& a : apps) add(a.name, a.name, a.comment, 0, [this, a] { launchApp(a); goToTv(); });
      add("Bazaar: install \"" + search.query + "\"", search.query, "", -95, [this, q = search.query] { bazaar.open(q); });
      add("YouTube: find \"" + search.query + "\"", search.query, "", -96, [this, q = search.query] { music.open(), music.paste(q); });
      if (youtubeLink(search.query)) f.push_back({"Play this link on the record player", 999, [this, q = search.query] { music.playLink(q); }});
      for (size_t i = 0; i < music.records().size(); ++i)
        add("Play " + music.records()[i].title + "  (record)", music.records()[i].title, "record music", 3, [this, i] { music.play(i); });
      auto act = [&](const char* n, std::function<void()> fn) { add(n, n, "", -5, std::move(fn)); };
      if (music.on()) act(music.playing() ? "Pause the music" : "Play the music", [this] { music.toggle(); }), act("Next song", [this] { music.skip(1); });
      act("Record player", [this] { music.open(); });
      if (session) {
        act("Lock", [this] { lock(); });
        act("Sleep", [this] { power("suspend"); });
        act("Log out", [this] { startLeaving(Leave::Logout); });
        act("Restart", [this] { startLeaving(Leave::Restart); });
        act("Shut down", [this] { startLeaving(Leave::Shutdown); });
      }
    }
    std::stable_sort(f.begin(), f.end(), [](auto& a, auto& b) { return a.score > b.score; });
    if (f.size() > 8) f.resize(8);
  }
  void goToTv() {
    if (modes.mode() == Mode::Walk) modes.press({Key::E}, true);
  }
  std::string typed(SDL_Scancode sc) const {  // the character a key gives in the current layout
    if (held[SDL_SCANCODE_LCTRL] || held[SDL_SCANCODE_RCTRL] || held[SDL_SCANCODE_LALT]) return "";
    SDL_Keymod m = (held[SDL_SCANCODE_LSHIFT] || held[SDL_SCANCODE_RSHIFT] ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE) | (held[SDL_SCANCODE_RALT] ? SDL_KMOD_MODE : SDL_KMOD_NONE) | (SDL_GetModState() & SDL_KMOD_CAPS);
    SDL_Keycode kc = SDL_GetKeyFromScancode(sc, m, false);
    if (kc < 32 || kc == 127 || (kc & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK))) return "";
    char u[8];
    *SDL_UCS4ToUTF8(kc, u) = 0;
    return u;
  }
  void searchKey(SDL_Scancode sc) {
    int n = int(search.found.size());
    if (sc == SDL_SCANCODE_ESCAPE) { toggleSearch(); return; }
    if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
      if (!n) return;
      auto act = search.found[size_t(search.sel)].act;
      toggleSearch();
      act();
      return;
    }
    if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_TAB) { if (n) search.sel = (search.sel + 1) % n; return; }
    if (sc == SDL_SCANCODE_UP) { if (n) search.sel = (search.sel + n - 1) % n; return; }
    if (sc == SDL_SCANCODE_BACKSPACE) {
      while (!search.query.empty() && (search.query.back() & 0xC0) == 0x80) search.query.pop_back();
      if (!search.query.empty()) search.query.pop_back();
    } else {
      std::string t = typed(sc);
      if (t.empty() || search.query.size() > 60) return;
      search.query += t;
    }
    runSearch();
  }

  // ---- desktop controls -------------------------------------------------------
  bool systemKey(SDL_Scancode sc) {  // work everywhere, even in a fullscreen game
    if (!session) return false;      // nested: the host desktop has these
    if (sc == SDL_SCANCODE_L && (held[SDL_SCANCODE_LGUI] || held[SDL_SCANCODE_RGUI])) lock();
    else if (sc == SDL_SCANCODE_VOLUMEUP) volume("set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+");
    else if (sc == SDL_SCANCODE_VOLUMEDOWN) volume("set-volume @DEFAULT_AUDIO_SINK@ 5%-");
    else if (sc == SDL_SCANCODE_MUTE) volume("set-mute @DEFAULT_AUDIO_SINK@ toggle");
    else if (sc == SDL_SCANCODE_MEDIA_PLAY_PAUSE && music.recent()) music.toggle();
    else if (sc == SDL_SCANCODE_MEDIA_NEXT_TRACK && music.recent()) music.skip(1);
    else if (sc == SDL_SCANCODE_MEDIA_PREVIOUS_TRACK && music.recent()) music.skip(-1);
    else if (sc == SDL_SCANCODE_MEDIA_PLAY_PAUSE || sc == SDL_SCANCODE_MEDIA_PLAY || sc == SDL_SCANCODE_MEDIA_PAUSE) tray.media("PlayPause");
    else if (sc == SDL_SCANCODE_MEDIA_NEXT_TRACK) tray.media("Next");
    else if (sc == SDL_SCANCODE_MEDIA_PREVIOUS_TRACK) tray.media("Previous");
    else return false;
    return true;
  }
  void volume(const std::string& cmd) {
    std::string out;
    if (FILE* p = popen(("wpctl " + cmd + " 2>/dev/null && wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null").c_str(), "r")) {
      char b[64];
      while (fgets(b, sizeof b, p)) out += b;
      pclose(p);
    }
    float v = 0;
    std::erase_if(toasts, [](auto& t) { return t.text.starts_with("Volume") || t.text == "Muted"; });
    if (std::sscanf(out.c_str(), "Volume: %f", &v) != 1) say("No sound device");
    else say(out.find("MUTED") != std::string::npos ? "Muted" : "Volume " + std::to_string(int(std::lround(v * 100))) + "%", 1.5, true);
  }
  // The text copied last, in any app. It comes from that app, so it takes a moment.
  void readClipboard(std::function<void(const std::string&)> done) {
    if (pasting.fd >= 0) close(pasting.fd);
    pasting = {};
    int p[2];
    if (pipe2(p, O_CLOEXEC)) return;
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    pasting = {p[0], "", now() + 2, std::move(done)};
    wl.paste(p[1]);
  }
  void pollPaste() {
    char b[4096];
    while (pasting.fd >= 0) {
      ssize_t n = read(pasting.fd, b, sizeof b);
      if (n > 0 && pasting.text.size() < 8192) { pasting.text.append(b, size_t(n)); continue; }
      if (n < 0 && errno == EAGAIN && now() < pasting.until) return;
      close(pasting.fd), pasting.fd = -1;
      if (!pasting.text.empty()) stir(), pasting.done(std::exchange(pasting.text, ""));
    }
  }
  void pasteInto(std::string t) {
    t.erase(std::find_if(t.begin(), t.end(), [](char c) { return c == '\n' || c == '\r'; }), t.end());
    if (search.open) {
      if (search.query.size() + t.size() < 300) search.query += t, runSearch();
    } else if (music.isOpen()) music.paste(t);
    else if (bazaar.isOpen() && t.size() < 200) bazaar.key(SDL_SCANCODE_UNKNOWN, t);
  }
  void lock() {  // the display server's own secure locker, not ours
    helper({"busctl", "--user", "call", "org.freedesktop.ScreenSaver", "/ScreenSaver", "org.freedesktop.ScreenSaver", "Lock"});
  }

  void openMenu(std::string title, std::vector<Item> items) {
    menu = {std::move(title), std::move(items), 0};
    std::fill(std::begin(held), std::end(held), false);
  }
  void menuPick(int i) {
    auto act = menu.items[size_t(i)].act;
    menu.items.clear();
    if (act) act();
  }
  void menuMove(int d) {
    int n = int(menu.items.size());
    menu.sel = (menu.sel + d + n) % n;
  }
  void menuKey(SDL_Scancode sc) {
    SDL_Keycode kc = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    if (sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_W) menuMove(-1);
    else if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_S) menuMove(1);
    else if (sc == SDL_SCANCODE_RETURN || kc == SDLK_E) menuPick(menu.sel);
    else if (sc == SDL_SCANCODE_ESCAPE) menu.items.clear();
  }

  void doorMenu() {
    auto leave = [this](Leave k) { return [this, k] { startLeaving(k); }; };
    std::vector<Item> m{{"Stay", nullptr}};
    if (!session) {
      m.push_back({"Leave Cabin", leave(Leave::Logout)});
    } else {
      m.push_back({"Lock", [this] { lock(); }});
      m.push_back({"Sleep", [this] { power("suspend"); }});
      m.push_back({"Log out", leave(Leave::Logout)});
      m.push_back({"Restart", leave(Leave::Restart)});
      m.push_back({"Shut down", leave(Leave::Shutdown)});
    }
    if (refused != Leave::None) {
      const char* n[] = {"", "Log out", "Restart", "Shut down"};
      m.push_back({std::string(n[int(refused)]) + " anyway, losing unsaved work", [this] { after = refused; quit = true; }});
    }
    openMenu("Heading out?", m);
  }
  void benchMenu() {
    std::vector<Item> m{{"Terminal", [this] { launchInTerminal("Terminal", {}); }},
                        {"System monitor", [this] { launchInTerminal("System monitor", {findProgram("btop").empty() ? "top" : "btop"}); }}};
    if (!findProgram("nmtui").empty()) m.push_back({"Network", [this] { launchInTerminal("Network", {"nmtui"}, "", "network-wireless"); }});
    if (!findProgram("systemsettings").empty()) m.push_back({"Settings", [this] { launch("Settings", {"systemsettings"}, "", "systemsettings"); }});
    openMenu("Workbench", m);
  }
  void power(const std::string& verb) {
    if (privateBus) std::fprintf(stderr, "cabin: test run, not doing: systemctl %s\n", verb.c_str());
    else helper({"systemctl", verb});
  }

  // Asks every app to close and leaves only once they all have, so an app with
  // unsaved work can object. After that the door offers to leave anyway.
  void startLeaving(Leave k) {
    if (bazaar.busy()) {  // half an update is worse than a late night
      say("The Bazaar is still working (" + bazaar.jobName() + "). Try again when it is done", 6);
      return;
    }
    leaving = k;
    refused = Leave::None;
    leaveBy = now() + 8;
    for (int i = 0; i < SlotTable::kSlots; ++i) closeSlot(i);
    if (table.active >= 0) say("Closing apps...", 8);
  }
  void checkLeaving() {
    if (leaving == Leave::None) return;
    int i = table.find([](auto&) { return true; });
    if (i < 0) {
      after = leaving;
      quit = true;
    } else if (now() > leaveBy) {
      refused = leaving;
      leaving = Leave::None;
      table.show(i);
      say(table.slots[i]->name + " is still open. It may have unsaved work: check the TV", 10);
    }
  }

  void closeSlot(int i) {
    auto& s = table.slots[i];
    if (!s) return;
    if (s->window) wl.close(s->window);  // the app may ask about unsaved work
    else if (s->pid > 0) kill(s->pid, SIGTERM);
  }

  void interact() {
    if (int from = carried(); from >= 0) {
      carrying = 0;
      if (look.kind == Hit::Slot && look.i != from) moveCase(from, look.i);
      return;
    }
    switch (look.kind) {
      case Hit::Case: launchApp(apps[look.i]); break;
      case Hit::Slot:
        if (look.i == SlotTable::kPile && table.piled() > 1) pileMenu();
        else table.show(look.i);
        break;
      case Hit::Bazaar: std::fill(std::begin(held), std::end(held), false), bazaar.open(); break;
      case Hit::Player: std::fill(std::begin(held), std::end(held), false), music.open(); break;
      case Hit::Record:
        if (onPlayer(look.i)) music.toggle();
        else music.play(size_t(look.i));
        break;
      case Hit::Sofa: sitDown(); break;
      case Hit::Bench: benchMenu(); break;
      case Hit::Door: doorMenu(); break;
      case Hit::Patio:
        if (patioOpen && inWay()) say("You are standing in the doorway", 2);
        else patioOpen = !patioOpen;
        break;
      case Hit::Tray: tray.activate(size_t(look.i)); break;
      default: break;
    }
  }

  bool onPlayer(int i) const { return music.on() && music.on()->id == music.records()[size_t(i)].id; }

  void sitDown() {
    V3 at = body.pos + body.forward() * look.t;
    bool shortEnd = at.x < -1.1f && at.z < .85f;
    seated = true;
    glideTo(shortEnd ? V3{-1.42f, .84f, .32f} : V3{std::clamp(at.x, -.95f, 1.25f), .84f, 1.22f});
    glide.yaw = std::remainder(std::atan2(kTv.x - glide.to.x, glide.to.z - kTv.z) - body.yaw, 2 * float(M_PI));  // the short way round to the TV
    glide.pitch = .12f - body.pitch;
    say("Walk to stand up");
  }
  void standUp() {
    seated = false;
    float x = std::clamp(body.pos.x, -.9f, 1.3f);
    glideTo({x, 1.65f + floorAt(x, .65f), .65f});
  }
  void glideTo(V3 to) { glide = {body.pos, to, 0, 0, 0}; }

  float fitDistance() const {  // where the TV exactly fills the tighter screen axis
    float t = std::tan(fov / 2);
    return std::max(kTvH / (2 * t), kTvW / (2 * t * float(w) / float(h)));
  }
  float tvDistance() const { return fitDistance() * mix(1 / .86f, 1, std::clamp(modes.blend() - 1, 0.f, 1.f)); }

  // Monitor pixel -> TV plane, or the app's picture on a side monitor -> Wayland window pixel.
  void pointer(float x, float y) {
    mx = x, my = y;
    if (!appInput()) return;
    WindowId id = shownOn(over);
    auto [pw, ph] = pixels(over);
    float u, v;
    if (over) {  // as in Renderer::blitFit
      float k = std::min(float(pw) / float(opt.tvW), float(ph) / float(opt.tvH));
      u = .5f + (x - float(pw) / 2) / (float(opt.tvW) * k), v = .5f + (y - float(ph) / 2) / (float(opt.tvH) * k);
    } else {
      float t = std::tan(fov / 2) * tvDistance(), a = float(w) / float(h);
      u = .5f + (x / float(w) * 2 - 1) * a * t / kTvW;
      v = .5f + (y / float(h) * 2 - 1) * t / kTvH;
    }
    if (!id || u < 0 || v < 0 || u >= 1 || v >= 1) wl.pointerLeave();
    else wl.pointerMotion(id, u * float(opt.tvW), v * float(opt.tvH), ms());
  }
  // Something dragged across monitors: finds the one it is over from a position relative to another.
  void carry(int from, float x, float y) {
    int ww, wh;
    SDL_GetWindowSize(windowOn(from), &ww, &wh);
    if (x < 0 && from > -1 && windowOn(from - 1)) {
      SDL_GetWindowSize(windowOn(--from), &ww, &wh), x += float(ww);
    } else if (x >= float(ww) && from < 1 && windowOn(from + 1)) {
      x -= float(ww), ++from;
    }
    over = from;
    float d = SDL_GetWindowPixelDensity(windowOn(from));
    pointer(x * d, y * d);
  }
  int cardRow() const {  // the search result or menu entry under the pointer, -1 none, -2 outside
    if (mx < cardX || my < cardY || mx >= cardX + float(cardDrawn.w) || my >= cardY + float(cardDrawn.h)) return -2;
    return r.cardRow(my - cardY, std::max(1.f, float(h) / 900));
  }
  void hover(float x, float y) {
    mx = x, my = y;
    if (!menu.items.empty() || search.open) {
      int i = cardRow();
      if (!menu.items.empty() ? i >= 0 && i < int(menu.items.size()) : i >= 0 && i < int(search.found.size())) (menu.items.empty() ? search.sel : menu.sel) = i;
    } else if (music.isOpen()) {
      music.point(x, y);
    } else {
      bazaar.point(x, y);
    }
  }
  void button(int b, bool down) {
    if (down) superAlone = false;
    if (panelOpen()) {
      if (!down || b != 1) return;
      if (menu.items.empty() && !search.open) { music.isOpen() ? music.click() : bazaar.click(); return; }
      int i = cardRow();
      if (i == -2) {
        if (menu.items.empty()) toggleSearch();
        else menu.items.clear();
      } else if (i >= 0) {
        if (menu.items.empty()) searchKey(SDL_SCANCODE_RETURN);
        else menuPick(menu.sel);
      }
      return;
    }
    static const uint32_t map[] = {0, 0x110, 0x112, 0x111, 0x113, 0x114};  // BTN_LEFT, MIDDLE, RIGHT, SIDE, EXTRA
    if (modes.mode() == Mode::Walk) {
      if (down && b == 1) {
        if (!captured) captured = true;
        else interact();
      }
    } else if (b < 6 && (appInput() || !down)) {
      if (down && over != table.at && table.on(over) >= 0) table.at = over, syncFocus();  // click to type there
      wl.pointerButton(map[b], down, ms());
    }
  }
  // x and y: in clicks, a touchpad moves by parts of one. dx and dy: the whole ones.
  void wheel(float x, float y, int dx, int dy) {
    if (!menu.items.empty()) { if (dy) menuMove(dy > 0 ? 1 : -1); return; }
    if (search.open) return;
    if (bazaar.isOpen()) { if (dy) bazaar.wheel(dy); return; }
    if (music.isOpen()) { if (dy) music.wheel(dy); return; }
    if (appInput()) { wl.pointerAxis(x, y, dx, dy, ms()); return; }
    if (look.kind == Hit::Tv && dy) volume(dy < 0 ? "set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+" : "set-volume @DEFAULT_AUDIO_SINK@ 5%-");
    if (look.kind == Hit::Player && dy) {
      music.louder(dy < 0 ? 5 : -5);
      std::erase_if(toasts, [](auto& t) { return t.text.starts_with("Record player volume"); });
      say("Record player volume " + std::to_string(music.volume()) + "%", 1.5);
    }
    int bay = look.kind == Hit::Bay ? look.i : look.kind == Hit::Case ? int(apps[look.i].shelf) : -1;
    if (bay < 0) return;
    int pages = std::max(1, (int(bays[bay].size()) + kPerPage - 1) / kPerPage);
    page[bay] = std::clamp(page[bay] + dy, 0, pages - 1);
  }

  void syncFocus() {
    WindowId want = appInput() ? typing() : 0;
    static WindowId had = 0;
    wl.focus(want);
    static uint32_t layout = 0;
    if (want && (want != had || layout != hostKeys.layout)) {
      SDL_Keymod m = SDL_GetModState();
      wl.setLocks(m & SDL_KMOD_CAPS, m & SDL_KMOD_NUM, layout = hostKeys.layout);
    }
    if (want && want != had) pointer(mx, my);
    had = want;
  }

  // Shows the app's cursor over the TV and hands the mouse to games that lock it.
  void syncCursor() {
    bool app = appInput(), locked = app && wl.pointerLocked();
    if (wasLocked && !locked && modes.mode() != Mode::Walk) {
      if (double x, y; wl.takeCursorHint(&x, &y) && !over) {  // back to where the game left it
        float t = std::tan(fov / 2) * tvDistance(), a = float(w) / float(h), d = SDL_GetWindowPixelDensity(win);
        mx = ((float(x) / float(opt.tvW) - .5f) * kTvW / (a * t) + 1) / 2 * float(w);
        my = ((float(y) / float(opt.tvH) - .5f) * kTvH / t + 1) / 2 * float(h);
        SDL_WarpMouseInWindow(win, mx / d, my / d);
      }
    }
    wasLocked = locked;
    const Cursor& c = wl.cursor();
    Cursor::Kind kind = app ? c.kind : Cursor::Default;
    if (locked || (modes.mode() == Mode::Walk && captured && !panelOpen())) kind = Cursor::Hidden;  // not always locked for real, see canLock()
    if (kind == Cursor::Image && (c.serial != cursorSerial || !appCursor)) {
      std::vector<uint32_t> px = c.argb;
      for (auto& p : px)  // SDL wants straight alpha
        if (uint32_t al = p >> 24; al && al < 255) {
          auto un = [&](int sh) { return std::min(255u, ((p >> sh) & 255) * 255 / al) << sh; };
          p = al << 24 | un(16) | un(8) | un(0);
        }
      SDL_Surface* s = SDL_CreateSurfaceFrom(c.w, c.h, SDL_PIXELFORMAT_ARGB8888, px.data(), c.w * 4);
      SDL_Cursor* n = s ? SDL_CreateColorCursor(s, std::clamp(c.hotX, 0, c.w - 1), std::clamp(c.hotY, 0, c.h - 1)) : nullptr;
      SDL_DestroySurface(s);
      if (n) {
        SDL_SetCursor(n);
        if (appCursor) SDL_DestroyCursor(appCursor);
        appCursor = n;
      }
      cursorSerial = c.serial;
    } else if (kind != Cursor::Image && appCursor) {
      SDL_SetCursor(SDL_GetDefaultCursor());
      SDL_DestroyCursor(appCursor);
      appCursor = nullptr;
    }
    bool show = kind != Cursor::Hidden;
    if (show != cursorShown) {
      if (show) SDL_ShowCursor();
      else SDL_HideCursor();
      cursorShown = show;
    }
  }

  // ---- world ---------------------------------------------------------------------
  static V3 casePos(int bay, int n) {
    int col = n % kCols, row = n / kCols;
    return {kShelfX - .04f, 2.0f - float(row) * .33f, kShelfZ + kBayW * (float(bay) + 1) - .12f - float(col) * .164f};
  }
  // Where a case lies on the table: 1 to 5 in the back row as seen from the sofa, then
  // 6 to 9 and the pile.
  static constexpr float kCaseH = .0235f;
  V3 slotPos(int i) const {
    int k = std::min(i, SlotTable::kPile), under = i < SlotTable::kPile ? 0 : std::max(0, std::min(table.piled(), 14) - 1 - (i - SlotTable::kPile));
    float skew = under ? .006f * float(under % 3 - 1) : 0;
    return {-.60f + float(k % 5) * .30f + skew, .106f + float(under) * kCaseH, k < 5 ? -.297f : .092f};
  }

  // Tray icons stand on the TV bench, either side of the soundbar.
  static V3 trayPos(int i) { return {(i < 4 ? .84f : -1.38f) + float(i % 4) * .18f, .57f, kZ0 + .34f}; }

  // What you cannot walk through. R: how far to stay away.
  static bool hits(const Solid& s, float x, float z) {
    constexpr float R = .25f;
    return x > s.x0 - R && x < s.x1 + R && z > s.z0 - R && z < s.z1 + R;
  }
  bool inWay() const { return hits(leafSolid(0), body.pos.x, body.pos.z); }
  void slideDoor(float dt) {
    if (slid == float(patioOpen)) return;
    if (!patioOpen && inWay()) patioOpen = true;  // it never closes on you
    slid = patioOpen ? std::min(1.f, slid + dt / .7f) : std::max(0.f, slid - dt / .7f);
  }

  Target pick(V3 o, V3 d) const {
    Target best;
    float bt = 1e9f;
    auto test = [&](Hit k, int i, V3 c, V3 s, float range, float bias = 0) {
      float t;
      if (Aabb{c - s * .5f, c + s * .5f}.hit(o, d, &t) && t < range && t - bias < bt) best = {k, i, t}, bt = t - bias;
    };
    test(Hit::Tv, 0, kTv, {kTvW + .1f, kTvH + .1f, .12f}, 7);
    test(Hit::Bazaar, 0, {5, 1.3f, -2.8f}, {3, 2.6f, 2.4f}, 2.5f);
    test(Hit::Door, 0, {-3.9f, 1.2f, kZ1 + .1f}, {1.6f, 2.4f, .2f}, 2.5f);
    test(Hit::Patio, 0, kPatio, {2.2f, 2.3f, .1f}, 2.5f);
    if (!seated) test(Hit::Sofa, 0, {0, .15f, 1.40f}, {3.9f, 1, .80f}, 2.8f, -9), test(Hit::Sofa, 1, {-1.6f, .15f, .35f}, {.75f, 1, 1.3f}, 2.8f, -9);  // only if nothing else is meant
    test(Hit::Bench, 0, {5.9f, 1.2f, 2.2f}, {1.2f, 1.4f, 4}, 2.5f);
    test(Hit::Player, 0, {1.55f, .5f, kZ1 - .25f}, {1.75f, 1.0f, .5f}, 2.8f);
    for (int i = 0; i < std::min(kRecords, int(music.records().size())); ++i) test(Hit::Record, i, recordAt(i) - V3{.02f, 0, 0}, {.36f, .36f, .08f}, 3.4f, .1f);
    for (int i = 0; i < std::min(8, int(tray.items().size())); ++i) test(Hit::Tray, i, trayPos(i), {.15f, .15f, .1f}, 4.5f, .3f);
    for (int b = 0; b < kShelves; ++b) {
      test(Hit::Bay, b, {kX0 + .18f, 1.4f, kShelfZ + kBayW * (float(b) + .5f)}, {.36f, 2.6f, kBayW}, 3.2f);
      for (int n = 0; n < kPerPage && page[b] * kPerPage + n < int(bays[b].size()); ++n)
        test(Hit::Case, bays[b][page[b] * kPerPage + n], casePos(b, n), {.06f, .24f, .15f}, 3.2f, .1f);
    }
    for (int i = 0; i <= SlotTable::kPile; ++i)
      if (table.slots[i] || carrying) {
        V3 p = slotPos(i);
        float top = p.y + .06f;
        test(Hit::Slot, i, {p.x, (.07f + top) / 2, p.z}, {.28f, top - .07f, .37f}, 3, .05f);
      }
    return best;
  }

  void update(float dt) {
    SDL_GetWindowSizeInPixels(win, &w, &h);
    for (auto& s : side) if (s.win) SDL_GetWindowSizeInPixels(s.win, &s.w, &s.h);
    if (placeAt && now() > placeAt) placeSides();
    if (focusLost && SDL_GetKeyboardFocus()) focusLost = 0;
    if (focusLost && now() - focusLost > .1) focusLost = 0, wl.focus(0);
    modes.tick(dt);
    bool walk = modes.mode() == Mode::Walk;
    bool steer = !panelOpen() && ((walk && captured) || (appInput() && wl.pointerLocked()));  // movement matters, not position
    // The mouse can be held only by the window that has the keyboard too, so that goes to
    // whichever monitor the pointer was on.
    if (steer && now() - lastMove < .2 && now() > nextRaise && SDL_GetKeyboardFocus() && SDL_GetKeyboardFocus() != windowOn(over)) {
      nextRaise = now() + .3;
      SDL_RaiseWindow(windowOn(over));
    }
    for (int k : {-1, 0, 1})
      if (SDL_Window* to = windowOn(k)) {
        bool grab = steer && hostKeys.canLock() && SDL_GetKeyboardFocus() == to;
        if (SDL_GetWindowRelativeMouseMode(to) != grab) SDL_SetWindowRelativeMouseMode(to, grab), lastAt = {-1, -1};
        if (SDL_GetWindowKeyboardGrab(to) == walk) SDL_SetWindowKeyboardGrab(to, !walk);  // host shortcuts go to us
      }
    if (steer && !walk) edgeTurn(dt);
    if (glide.t < 1) {
      float was = smooth(0, 1, glide.t);
      glide.t = std::min(1.f, glide.t + dt / .6f);
      float is = smooth(0, 1, glide.t);
      body.pos = mix(glide.from, glide.to, is);
      turn(glide.yaw * (is - was), glide.pitch * (is - was));
    }
    slideDoor(dt);
    if (walk && !panelOpen()) {
      float f = float(held[SDL_SCANCODE_W] - held[SDL_SCANCODE_S]), s = float(held[SDL_SCANCODE_D] - held[SDL_SCANCODE_A]);
      if (float n = std::hypot(f, s); n > 0 && !seated && glide.t >= 1) {
        float v = (held[SDL_SCANCODE_LSHIFT] ? 4.6f : 2.6f) * dt / n, sy = std::sin(body.yaw), cy = std::cos(body.yaw);
        tryMove((sy * f + cy * s) * v, 0);  // one axis at a time slides along walls
        tryMove(0, (-cy * f + sy * s) * v);
      }
      float lx = float(held[SDL_SCANCODE_RIGHT] - held[SDL_SCANCODE_LEFT]), ly = float(held[SDL_SCANCODE_UP] - held[SDL_SCANCODE_DOWN]);
      turn(lx * 2 * dt, ly * 1.2f * dt);
      look = pick(body.pos, body.forward());
    }
    if (!seated && glide.t >= 1) body.pos.y = mix(body.pos.y, 1.65f + floorAt(body.pos.x, body.pos.z), std::min(1.f, dt * 10));
    hostKeys.poll();
    notifier.poll();
    tray.poll();
    bazaar.poll(now()), music.poll(now()), pollPaste();
    checkLeaving();
    syncFocus();
    syncCursor();
    if (modes.mode() == Mode::Full && !modes.settled() && !over) pointer(mx, my);
    if (now() >= nextSample) {
      nextSample = now() + 1;
      metrics.sample();
      paintPanel();
      paintClock();
      checkShelf();
      bool want = false;
      for (int k : {-1, 0, 1}) want |= shownOn(k) && wl.keepsAwake(shownOn(k));  // a video on the TV holds off the lock screen
      if (want != awake) {
        if (want) SDL_DisableScreenSaver();
        else SDL_EnableScreenSaver();
        awake = want;
      }
      for (int i = 0; i < SlotTable::kSlots; ++i)  // hidden apps tick at 1 Hz instead of stalling
        if (table.slots[i] && table.slots[i]->window && table.slots[i]->window != shown() && (table.screenOf(i) == SlotTable::kHidden || !table.screenOf(i))) wl.frameDone(table.slots[i]->window, ms());
    }
  }
  void tryMove(float dx, float dz) {
    constexpr float R = .25f;
    float x = std::clamp(body.pos.x + dx, kX0 + R, kX1 - R), z = std::clamp(body.pos.z + dz, -7.2f, 6.2f);
    if (z < kZ0 || z > kZ1) x = std::clamp(x, -5.6f, -2.8f);  // patio deck and porch
    if (hits(leafSolid(smooth(0, 1, slid)), x, z)) return;
    for (auto& s : solids()) if (hits(s, x, z)) return;
    body.pos.x = x, body.pos.z = z;
  }

  static void words(cairo_t* c, const std::string& s, const char* font, double x, double y, int align = 0) {  // align: 0 left, 1 centre
    PangoLayout* l = pango_cairo_create_layout(c);
    PangoFontDescription* d = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, d), pango_font_description_free(d);
    pango_layout_set_text(l, s.c_str(), -1);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    cairo_move_to(c, align ? x - tw / 2.0 : x, y - th / 2.0);
    pango_cairo_show_layout(c, l);
    g_object_unref(l);
  }
  // The workbench screens: load now, load over time, and this computer.
  void paintPanel() {
    static constexpr double hue[3][3] = {{.25, 1, .55}, {.35, .80, 1}, {1, .72, .30}};
    static const char* name[3] = {"CPU", "RAM", "GPU"};
    auto back = [](cairo_t* c) { cairo_set_source_rgb(c, .015, .045, .04), cairo_paint(c); };
    r.paint(panel, 512, 298, [&](cairo_t* c) {
      back(c);
      cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
      for (int i = 0; i < 3; ++i) {
        double x = 92 + i * 164, y = 140, v = std::array{metrics.cpu, metrics.ram, metrics.gpu}[size_t(i)], a0 = .75 * M_PI;
        cairo_set_line_width(c, 15);
        cairo_set_source_rgba(c, hue[i][0], hue[i][1], hue[i][2], .16), cairo_new_path(c), cairo_arc(c, x, y, 58, a0, a0 + 1.5 * M_PI), cairo_stroke(c);
        if (v >= 0) {
          if (v > .9) cairo_set_source_rgb(c, 1, .35, .25);
          else cairo_set_source_rgb(c, hue[i][0], hue[i][1], hue[i][2]);
          cairo_new_path(c), cairo_arc(c, x, y, 58, a0, a0 + 1.5 * M_PI * std::clamp(v, .01, 1.)), cairo_stroke(c);
        }
        cairo_set_source_rgb(c, .88, 1, .95);
        words(c, v < 0 ? "n/a" : std::to_string(int(v * 100 + .5)) + "%", "Sans Bold 19", x, y, 1);
        cairo_set_source_rgb(c, .55, .75, .68), words(c, name[i], "Sans Bold 15", x, y + 66, 1);
      }
    });
    r.paint(graph, 640, 372, [&](cairo_t* c) {
      back(c);
      cairo_set_line_width(c, 1), cairo_set_source_rgba(c, .3, .8, .6, .14);
      for (int i = 0; i <= 4; ++i) cairo_move_to(c, 20, 70 + i * 70), cairo_line_to(c, 620, 70 + i * 70), cairo_stroke(c);
      for (int i = 0; i < 3; ++i) {
        cairo_set_source_rgb(c, hue[i][0], hue[i][1], hue[i][2]), words(c, name[i], "Sans Bold 17", 24 + i * 90, 34);
        size_t n = metrics.history.size();
        if (n < 2 || metrics.history.back()[size_t(i)] < 0) continue;
        cairo_new_path(c);
        for (size_t k = 0; k < n; ++k) cairo_line_to(c, 620 - double(n - 1 - k) * 600 / 89, 350 - 280 * std::clamp(metrics.history[k][size_t(i)], 0.f, 1.f));
        cairo_set_line_width(c, 3.5), cairo_stroke_preserve(c);
        cairo_line_to(c, 620, 350), cairo_line_to(c, 620 - double(n - 1) * 600 / 89, 350), cairo_close_path(c);
        cairo_set_source_rgba(c, hue[i][0], hue[i][1], hue[i][2], .10), cairo_fill(c);
      }
    });
    utsname u{};
    uname(&u);
    double up = 0;
    std::ifstream("/proc/uptime") >> up;
    std::error_code ec;
    auto disk = std::filesystem::space("/", ec);
    int m_ = int(up / 60);
    std::string rows[4][2] = {{"Name", u.nodename}, {"Kernel", u.release}, {"Up for", (m_ >= 60 ? std::to_string(m_ / 60) + " h " : "") + std::to_string(m_ % 60) + " min"},
                              {"Disk free", ec ? "n/a" : std::to_string(disk.available >> 30) + " of " + std::to_string(disk.capacity >> 30) + " GB"}};
    r.paint(facts, 512, 298, [&](cairo_t* c) {
      back(c);
      for (int i = 0; i < 4; ++i) {
        cairo_set_source_rgb(c, .35, .85, .60), words(c, rows[i][0], "Sans 15", 30, 52 + i * 64);
        cairo_set_source_rgb(c, .88, 1, .95), words(c, rows[i][1], "Sans Bold 16", 190, 52 + i * 64);
      }
    });
  }

  void paintClock() {
    char t[64];
    time_t s = time(nullptr);
    strftime(t, sizeof t, "%H:%M\n%a %-d %b\n%A, %-d %B", localtime(&s));
    if (clockText == t) return;
    clockText = t;
    std::istringstream in(clockText);
    std::string hm, day, longDay;
    std::getline(in, hm), std::getline(in, day), std::getline(in, longDay);
    r.paint(clock, 352, 176, [&](cairo_t* c) {
      cairo_set_source_rgb(c, .035, .03, .028), cairo_paint(c);
      cairo_set_source_rgb(c, 1, .83, .56);
      words(c, hm, "Sans Bold 56", 176, 72, 1), words(c, day, "Sans Medium 21", 176, 142, 1);
    });
    r.paint(idle, 1920, 1080, [&](cairo_t* c) {  // what the TV shows with no app: hills under an aurora
      cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, 0, 1080);
      cairo_pattern_add_color_stop_rgb(g, 0, .012, .035, .060), cairo_pattern_add_color_stop_rgb(g, .65, .03, .16, .17), cairo_pattern_add_color_stop_rgb(g, 1, .05, .24, .21);
      cairo_set_source(c, g), cairo_paint(c), cairo_pattern_destroy(g);
      uint32_t seed = 5;
      auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return double(seed >> 8) / 16777216.; };
      for (int i = 0; i < 260; ++i) {
        double x = rnd() * 1920, y = rnd() * 640, q = rnd();
        cairo_set_source_rgba(c, .85, 1, .97, .15 + q * .6), cairo_arc(c, x, y, .6 + q * q * 1.5, 0, 2 * M_PI), cairo_fill(c);
      }
      cairo_set_operator(c, CAIRO_OPERATOR_ADD);
      for (int b = 0; b < 3; ++b)
        for (int x = -10; x < 1930; x += 3) {
          double q = x / 1920. * 6.28, y = 430 - b * 95 + 80 * std::sin(q * .9 + b * 1.9) + 34 * std::sin(q * 2.7 + b), l = 250 + 90 * std::sin(q * 1.6 + b * 2.3) + 26 * std::sin(x * .071 + b);
          double al = .115 * (.6 + .4 * std::sin(q * 3.1 + b * 1.3)) * (.82 + .18 * std::sin(x * .19 + std::sin(x * .043) * 3));
          g = cairo_pattern_create_linear(0, y - l, 0, y + 40);
          cairo_pattern_add_color_stop_rgba(g, 0, .10, .35, .75, 0), cairo_pattern_add_color_stop_rgba(g, .7, b == 1 ? .10 : .05, .85, .62, al), cairo_pattern_add_color_stop_rgba(g, 1, .2, 1, .7, 0);
          cairo_set_source(c, g), cairo_rectangle(c, x, y - l, 3, l + 40), cairo_fill(c), cairo_pattern_destroy(g);
        }
      cairo_set_operator(c, CAIRO_OPERATOR_OVER);
      for (int i = 0; i < 4; ++i) {
        cairo_move_to(c, 0, 1080);
        for (int x = 0; x <= 1920; x += 6) {
          double q = x * .0016 * (1 + i * .35) + i * 4.1;
          cairo_line_to(c, x, 760 + i * 78 - (115 - i * 20) * std::fabs(std::sin(q)) - 32 * std::sin(q * 2.9 + i) - 6 * std::sin(q * 13));
        }
        cairo_line_to(c, 1920, 1080), cairo_close_path(c);
        cairo_set_source_rgb(c, .028 - i * .006, .13 - i * .030, .135 - i * .030), cairo_fill(c);
      }
      cairo_set_source_rgb(c, .93, 1, .98);
      words(c, hm, "Sans Light 118", 960, 400, 1), words(c, longDay, "Sans 30", 960, 535, 1);
      cairo_set_source_rgba(c, .85, 1, .95, .72), words(c, "Pick a case from the shelf, or tap Super to search", "Sans 21", 960, 985, 1);
    });
  }

  // ---- drawing --------------------------------------------------------------------------
  // What is new decides what gets drawn:
  // - the room while the view or something in it moves, every frame; else 30 times a second,
  //   for the fire and the garden, 20 at the TV, and not at all during a fullscreen app;
  // - an app on the TV whenever it has a new picture, over the room as last drawn;
  // - prompts and panels when they change.
  // Returns whether the middle monitor has something new to show.
  bool draw() {
    double t = now();
    WindowId aw = shown();
    bool inRoom = modes.blend() < 2.f, walk = modes.mode() == Mode::Walk, still = modes.settled() && !walk, every = !shots.empty() || bench.until > 0;
    arrange();
    Camera c = camera();
    if (dot(c.pos - drawnFrom.pos, c.pos - drawnFrom.pos) > 1e-9f || c.yaw != drawnFrom.yaw || c.pitch != drawnFrom.pitch || !modes.settled() || scene.settling()) live();
    if (aw != drawnApp || prompt() != drawnPrompt || (!toasts.empty() && std::any_of(toasts.begin(), toasts.end(), [&](auto& x) { return t >= x.until; }))) stir();
    bool news = aw && wl.fresh(aw);
    auto due = [&](double last, double rate) { return t - last > 1 / rate - pace / 2; };

    bool wide = roomOn(-1) || roomOn(1);
    Area a = wide ? together(false) : areaOf(0);
    bool seen = walk && news && dot(c.forward(), kTv - c.pos) > 0;  // a film on the TV, watched from the sofa
    roomNew = inRoom && (every || t < liveUntil || wide != drawnWide || a != drawnArea || due(roomAt, still ? 20 : seen ? 60 : 30));
    swapped = every || roomNew || t < stirUntil || (news && !walk) || due(shownAt, panelOpen() ? 30 : 1);
    if (roomNew) drawRoom(wide, a, c);
    if (swapped) {
      Picture tv = roomNew || !walk || !inRoom ? tvPicture() : Picture{};
      if (!inRoom) r.blitFit(tv.id, tv.w, tv.h, w, h);  // the room is not drawn at all
      else {
        showRoom(0);
        if (still) {  // straight ahead and nothing in front of it, so it goes on top, sharp and with the app's latest picture
          float k = float(h) / (std::tan(fov / 2) * 2 * (tvDistance() - kTvOut)), tw = kTvW * k, th = kTvH * k;
          r.overlay(w, h), glDisable(GL_BLEND), r.sprite(tv.id, (float(w) - tw) / 2, (float(h) - th) / 2, tw, th);
        }
      }
      hud();
      shownAt = t, drawnApp = aw, drawnPrompt = prompt();
    }
    if (aw && !wl.fresh(aw)) wl.frameDone(aw, ms());  // one picture at a time
    wl.flush();
    return swapped;
  }
  struct Picture { GLuint id; int w, h; };
  Picture tvPicture() {
    GLuint t = shown() ? wl.texture(shown()) : 0;
    return t ? Picture{t, opt.tvW, opt.tvH} : Picture{idle.id, idle.w, idle.h};
  }

  // The room is one picture from one camera, as large as all the monitors that show it
  // together, and each shows its part. Places are in pixels of the middle monitor, from
  // its upper left corner, as the monitors are arranged in the system's settings.
  struct Area { int x, y, w, h; bool operator==(const Area&) const = default; };
  bool roomOn(int screen) const { return !screen || (windowOn(screen) && pixels(screen).first && !shownOn(screen)); }
  Area areaOf(int screen) const {
    if (!screen) return {0, 0, w, h};
    SDL_Rect m, b;
    if (opt.sides || !SDL_GetDisplayBounds(SDL_GetDisplayForWindow(win), &m) || !SDL_GetDisplayBounds(side[screen > 0].display, &b)) return {screen * w, 0, w, h};
    float d = float(w) / float(std::max(1, m.w));
    auto px = [&](int v) { return int(std::lround(float(v) * d)); };
    return {px(b.x - m.x), px(b.y - m.y), px(b.w), px(b.h)};
  }
  Area together(bool all) const {  // of every monitor, or only those that show the room
    Area a = areaOf(0);
    for (int k : {-1, 1})
      if (all ? windowOn(k) != nullptr : roomOn(k)) {
        Area s = areaOf(k);
        int x1 = std::max(a.x + a.w, s.x + s.w), y1 = std::max(a.y + a.h, s.y + s.h);
        a.x = std::min(a.x, s.x), a.y = std::min(a.y, s.y), a.w = x1 - a.x, a.h = y1 - a.y;
      }
    return a;
  }
  Camera camera() const {
    float t = std::min(1.f, modes.blend());
    t = t * t * (3 - 2 * t);
    Camera c;
    c.pos = mix(body.pos, kTv + V3{0, 0, tvDistance()}, t);
    c.yaw = std::remainder(body.yaw, 6.2831853f) * (1 - t);
    c.pitch = body.pitch * (1 - t);
    return c;
  }
  static constexpr float kTvOut = .031f;  // the picture is that far in front of the middle of the TV
  bool drawnWide = false;
  Area drawnArea{};
  void drawRoom(bool wide, Area a, const Camera& c) {
    GLuint tv = tvPicture().id;
    float k = std::tan(fov / 2) * 2 / float(h), cx = float(w) / 2, cy = float(h) / 2;
    scene.begin({c, a.w, a.h, (float(a.x) - cx) * k, (float(a.x + a.w) - cx) * k, (cy - float(a.y + a.h)) * k, (cy - float(a.y)) * k,
                 tv, hour >= 0 ? hour : clockHour(), float(std::fmod(now(), 3600)), wide, idler.at(now(), body.pos)});
    if (idler.busy() && dot(c.forward(), kKeeper - c.pos) > 0 && std::hypot(c.pos.x - kKeeper.x, c.pos.z - kKeeper.z) < 5) live();
    scene.picture(tv, kTv + V3{0, 0, kTvOut}, {kTvW / 2, 0, 0}, {0, kTvH / 2, 0}, Scene::Screen);
    drawPictures();
    scene.end();
    ++roomCount, roomAt = now(), drawnWide = wide, drawnArea = a, drawnFrom = c;
  }
  void showRoom(int screen) {
    Area a = areaOf(screen), in = drawnArea, all = together(true);
    auto [pw, ph] = pixels(screen);
    float whole[4] = {float(a.x - all.x) / float(all.w), float(all.y + all.h - a.y - a.h) / float(all.h), float(a.w) / float(all.w), float(a.h) / float(all.h)};
    scene.show(drawnWide, a.x - in.x, in.y + in.h - a.y - a.h, a.w, a.h, pw, ph, whole);
  }

  // After the middle one is on its way. During a fullscreen app the room to the sides
  // stands still, so games keep the GPU.
  void drawSides() {
    if (!side[0].win && !side[1].win) return;
    if (modes.blend() == 2.f && (roomOn(-1) || roomOn(1))) {
      bool want = !shots.empty() || now() - roomAt > 30;
      for (int k : {-1, 1}) want |= roomOn(k) && !side[k > 0].room;
      if (want) drawRoom(true, together(false), camera()), roomNew = true;
    }
    for (int k : {-1, 1}) {
      Side& s = side[k > 0];
      if (!s.win || !s.w) continue;
      WindowId id = shownOn(k);
      bool news = id && (wl.fresh(id) || s.app != id || !shots.empty());
      GLuint app = news ? wl.texture(id) : 0;
      if (id && !news) wl.frameDone(id, ms());
      if (!app && (id || !roomNew)) continue;  // an app that has yet to draw, or nothing new
      SDL_GL_MakeCurrent(s.win, gl);
      if (app) r.blitFit(app, opt.tvW, opt.tvH, s.w, s.h), wl.frameDone(id, ms());
      else showRoom(k);
      s.room = !app, s.app = app ? id : 0;
      for (auto& p : shots) savePng(p.substr(0, p.rfind('.')) + (k < 0 ? "-left.png" : "-right.png"), s.w, s.h);
      SDL_GL_SetSwapInterval(0);
      SDL_GL_SwapWindow(s.win);
    }
    SDL_GL_MakeCurrent(win, gl), wl.flush();
  }

  static float clockHour() {
    time_t s = time(nullptr);
    tm t{};
    localtime_r(&s, &t);
    return float(t.tm_hour) + float(t.tm_min) / 60;
  }

  // Cases, signs and books. Built again only when something moved.
  void arrange() {
    bool walk = modes.mode() == Mode::Walk;
    bool on = walk && (look.kind == Hit::Case || look.kind == Hit::Slot || look.kind == Hit::Record);
    if (on && (look.kind != lifted.kind || look.i != lifted.i)) lifted = look, lift = 0;
    lift = std::clamp(lift + (on ? .14f : -.14f), 0.f, 1.f);
    size_t key = 1469598103934665603u;
    auto mixIn = [&](size_t x) { key = (key ^ x) * 1099511628211u; };
    mixIn(size_t(stocked));
    for (int p : page) mixIn(size_t(p));
    for (auto& s : table.slots) mixIn(s ? std::hash<std::string>{}(s->name) : 0);
    if (carrying && carried() < 0) carrying = 0;
    mixIn(size_t(table.active + 1)), mixIn(tray.items().size()), mixIn(carrying);
    for (int i = 0; i < SlotTable::kSlots; ++i)
      if (auto& s = table.slots[i]) {
        V3 p = slotPos(i);
        if (s->rest && dot(p - *s->rest, p - *s->rest) > 1e-5f && flown(i) >= 1) s->flight = {*s->rest, now(), true};
        s->rest = p;
        mixIn(flown(i) < 1);
      }
    for (int i = 0; i < std::min(kRecords, int(music.records().size())); ++i) mixIn(std::hash<std::string>{}(music.records()[size_t(i)].id)), mixIn(onPlayer(i));
    mixIn(music.on() != nullptr);
    mixIn(size_t(slid * 8));  // a sliding door takes its shadow along in a few steps
    size_t shape = key;
    mixIn(size_t(slid * 1000)), mixIn(size_t(music.arm() * 500));
    for (int i = 0; i < SlotTable::kSlots; ++i) if (table.slots[i]) mixIn(size_t(flown(i) * 1000));
    mixIn(size_t(lift * 100)), mixIn(size_t(lifted.i) * 8 + size_t(lifted.kind));
    if (key == movingKey) return;
    live();
    static size_t shapeWas = 0;
    movingKey = key;
    moving.clear(), moving.block = false;
    for (int b = 0; b < kShelves; ++b) {
      int left = std::min(kPerPage, int(bays[b].size()) - page[b] * kPerPage);
      for (int n = 0; n < left; ++n) {
        int i = bays[b][page[b] * kPerPage + n];
        moving.box(caseAt(b, n, i), {.026f, .212f, .150f}, hashColor(apps[size_t(i)].name) * .55f, kGloss, .004f);
      }
      for (int row = (std::max(0, left) + kCols - 1) / kCols; row < kRows; ++row) books(moving, b, row, uint32_t(b * kRows + row + 1));
      auto [c, hw, hh, name] = signAt(b);
      moving.box(c - V3{.022f, 0, 0}, {.036f, hh * 2 + .05f, hw * 2 + .09f}, tint(b) * .80f, kGlow, .012f);
      moving.box(c - V3{.034f, 0, 0}, {.03f, hh * 2 + .075f, hw * 2 + .115f}, kBlack, kSatin, .012f);
    }
    for (int i = 0; i <= SlotTable::kPile; ++i) {  // the places: green, bright for the app in use
      V3 p = slotPos(i);
      bool act = i < SlotTable::kPile ? table.active == i : table.active >= i, aim = carrying && look.kind == Hit::Slot && look.i == i;
      moving.box({p.x, .0885f, p.z}, {.262f, .006f, .362f}, aim ? V3{1, .72f, .25f} : act ? V3{.30f, 1, .55f} : V3{.10f, .42f, .24f}, kGlow, .002f);
      moving.box({p.x, .0895f, p.z}, {.246f, .007f, .346f}, {.17f, .12f, .09f}, kGloss, .002f);
    }
    auto slab = [&](const Pose& q, float thick, V3 color, Material mat, float round) {
      size_t first = moving.v.size();
      moving.box({}, {q.w, q.h, thick}, color, mat, round);
      auto turn = [&](V3 a) { return q.r * a.x + q.u * a.y + cross(q.r, q.u) * a.z; };
      for (size_t k = first; k < moving.v.size(); ++k) moving.v[k].p = q.c + turn(moving.v[k].p), moving.v[k].n = turn(moving.v[k].n);
    };
    for (int i = 0; i < SlotTable::kSlots; ++i)
      if (table.slots[i]) slab(casePose(i), .022f, hashColor(table.slots[i]->name) * .55f, kGloss, .005f);
    for (int i = 0; i < std::min(kRecords, int(music.records().size())); ++i)
      if (!onPlayer(i)) slab(sleeve(i), .007f, {.88f, .85f, .79f}, kCard, .002f);
    if (music.on()) slab(sleeve(-1), .007f, {.88f, .85f, .79f}, kCard, .002f);
    {  // the arm of the record player, from its rest to the first song and on to the last
      float a = music.arm(), turn = a < 1 ? mix(.86f, .575f, smooth(0, 1, a)) : mix(.575f, .40f, a - 1), up = .012f * std::sin(std::min(1.f, a) * 3.1416f);
      V3 pivot{1.42f, kPlatter.y + .012f, kPlatter.z + .13f}, to = kPlatter - pivot;
      float th = std::atan2(to.z, to.x) + turn;
      V3 d{std::cos(th), 0, std::sin(th)}, tip = pivot + d * .235f + V3{0, up - .004f, 0}, side{-d.z, 0, d.x};
      moving.tube(pivot - d * .035f, tip - d * .03f, .0042f, .0036f, {.82f, .82f, .80f}, kSatin, 8), moving.tube(pivot - d * .060f, pivot - d * .030f, .012f, .012f, {.30f, .30f, .31f}, kSatin, 14);
      moving.tube(tip - d * .03f, tip + side * .006f, .006f, .005f, kBlack, kSatin, 8);
    }
    moving.at({});
    patioLeaf(moving, leafAt(smooth(0, 1, slid)));
    for (float z : {-.034f, .034f}) {  // handles
      V3 c = leafAt(smooth(0, 1, slid)) + V3{kLeafW / 2 - .033f, -.1f, z};
      moving.box(c, {.022f, .30f, .018f}, {.80f, .79f, .76f}, kSatin, .006f);
    }
    for (int i = 0; i < std::min(8, int(tray.items().size())); ++i) {
      V3 c = trayPos(i);
      moving.box(c, {.15f, .15f, .024f}, kOak, kWood, .012f), moving.box(c + V3{0, -.06f, -.03f}, {.09f, .02f, .06f}, kDark, kWood);
    }
    scene.setMoving(moving, shape != shapeWas);
    shapeWas = shape;
  }
  V3 caseAt(int bay, int n, int app) const {
    V3 p = casePos(bay, n) - V3{0, .008f, 0};
    if (lifted.kind == Hit::Case && lifted.i == app) p = p + V3{.075f, .012f, 0} * (lift * lift * (3 - 2 * lift));
    return p;
  }
  V3 slotCase(int i) const {
    V3 p = slotPos(i);
    if (carrying && table.slots[i]->id == carrying) p.y += .10f;
    else if (lifted.kind == Hit::Slot && lifted.i == i) p.y += .045f * lift;
    return p;
  }
  float flown(int i) const {
    auto& f = table.slots[i]->flight;
    return std::clamp(float(now() - f.start) / (f.flat ? .45f : .95f), 0.f, 1.f);
  }
  struct Pose { V3 c, r, u; float w, h; };
  Pose casePose(int i) const {  // of a slot's case: upright at the shelf, flat on the table, an arc between
    auto& f = table.slots[i]->flight;
    float t = flown(i), g = t * t * (3 - 2 * t), k = f.flat ? 1 : g;
    Pose p{mix(f.from, slotCase(i), g), {k, 0, k - 1}, {0, 1 - k, -k}, mix(.150f, .228f, k), mix(.212f, .312f, k)};
    p.c.y += (f.flat ? .35f : .9f) * g * (1 - g);
    p.r = t < 1 && !f.flat ? unit(p.r + V3{0, .35f * std::sin(k * 3.1416f), 0}) : p.r, p.u = unit(p.u - p.r * dot(p.u, p.r));
    return p;
  }
  Pose sleeve(int i) const {  // on its ledge; -1: next to the player, leaning against the wall
    if (i < 0) return {{1.76f, .52f + kSleeve / 2 - .004f, kZ1 - .105f}, {-1, 0, 0}, unit({0, 1, .22f}), kSleeve, kSleeve};
    Pose p{recordAt(i), {-1, 0, 0}, {0, 1, 0}, kSleeve, kSleeve};
    if (lifted.kind == Hit::Record && lifted.i == i) p.c = p.c + V3{0, .035f, -.02f} * lift;
    return p;
  }
  static V3 tint(int b) {
    static const V3 t[kShelves] = {{.95f, .50f, .10f}, {.12f, .42f, .92f}, {.92f, .16f, .16f}, {.50f, .24f, .86f}, {.08f, .68f, .32f}, {.78f, .22f, .72f}};
    return t[b];
  }
  struct Sign { V3 c; float hw, hh; std::string name; };
  Sign signAt(int b) {
    std::string name = kShelfNames[b];
    int pages = (int(bays[b].size()) + kPerPage - 1) / kPerPage;
    if (pages > 1) name += "  " + std::to_string(page[b] + 1) + "/" + std::to_string(pages);
    auto t = r.text(name, 64);
    float hh = .105f, hw = hh * float(t.w) / float(t.h);
    if (hw > .42f) hh *= .42f / hw, hw = .42f;
    return {{kShelfX + .035f, 2.44f, kShelfZ + kBayW * (float(b) + .5f)}, hw, hh, name};
  }

  // Everything with a texture: covers, lettering, screens.
  void drawPictures() {
    scene.picture(clock.id, {-4.2f, 2.58f, kZ0 + .047f}, {.35f, 0, 0}, {0, .175f, 0}, Scene::Glow, V3{1, 1, 1} * .9f);
    auto place = [](int i) { Screen s = screenAt(i); return s.mid + cross(s.right, {0, 1, 0}) * .002f + V3{0, .005f, 0}; };
    for (int i = 0; i < 3; ++i) scene.picture((i == 0 ? graph : i == 1 ? panel : facts).id, place(i), screenAt(i).right * (kScreenW / 2 - .012f), {0, kScreenH / 2 - .017f, 0}, Scene::Glow, V3{1, 1, 1} * 1.1f, (kScreenW / 2 - .012f) / kScreenBend);
    scene.picture(graph.id, {kX1 - .058f, 2.1f, 2.1f}, {0, 0, .77f}, {0, .432f, 0}, Scene::Glow);
    auto letters = [&](const std::string& s, V3 c, float hh, V3 gain) {
      auto t = r.text(s, 96);
      scene.picture(t.id, c, {hh * float(t.w) / float(t.h), 0, 0}, {0, hh, 0}, Scene::Glow, gain);
    };
    letters("BAZAAR", {4.97f, 2.295f, -1.478f}, .115f, {2.2f, 1.35f, .62f});
    letters("PACKAGES", {4.97f, 2.125f, -1.478f}, .060f, {.25f, 1.7f, .65f});
    for (int b = 0; b < kShelves; ++b) {
      auto [c, hw, hh, name] = signAt(b);
      scene.picture(r.text(name, 64).id, c, {0, 0, -hw}, {0, hh, 0}, Scene::Glow, V3{1, 1, 1} * 2.2f);
      for (int n = 0; n < kPerPage && page[b] * kPerPage + n < int(bays[b].size()); ++n) {
        int i = bays[b][page[b] * kPerPage + n];
        scene.picture(r.caseCover(apps[size_t(i)].name, hashColor(apps[size_t(i)].name), "", iconOf[size_t(i)]).id, caseAt(b, n, i) + V3{.0135f, 0, 0}, {0, 0, -.0735f}, {0, .1035f, 0}, Scene::Lit);
      }
    }
    for (int i = 0; i < SlotTable::kSlots; ++i) {
      if (auto& s = table.slots[i]) {
        if (i > SlotTable::kPile && flown(i) >= 1 && s->id != carrying) continue;  // covered by the one above
        Pose q = casePose(i);
        scene.picture(r.caseCover(s->name, hashColor(s->name), SlotTable::label(i), s->icon).id, q.c + cross(q.r, q.u) * .0115f, q.r * (q.w / 2 - .003f), q.u * (q.h / 2 - .003f), Scene::Lit, V3{1, 1, 1} * (s->window || flown(i) < 1 ? 1 : .35f));
      }
      if (i <= SlotTable::kPile && (!table.slots[i] || table.slots[i]->id == carrying || flown(i) < 1)) {
        V3 p = slotPos(i);
        auto t = r.text(SlotTable::label(i), 64);
        scene.picture(t.id, {p.x, .0938f, p.z}, {.085f * float(t.w) / float(t.h), 0, 0}, {0, 0, -.085f}, Scene::Glow, V3{1, 1, 1} * .8f);
      }
    }
    for (int i = 0; i < std::min(8, int(tray.items().size())); ++i) {
      auto& t = tray.items()[size_t(i)];
      auto& x = trayTex[t.owner + t.path];
      if (x.serial != t.serial) {
        x.serial = t.serial;
        std::error_code ec;
        std::string p;
        for (auto* ext : {".svg", ".png"})
          if (!t.iconDir.empty() && p.empty() && std::filesystem::exists(t.iconDir + "/" + t.icon + ext, ec)) p = t.iconDir + "/" + t.icon + ext;
        if (p.empty()) p = icons.find(t.icon);
        if (p.empty() && !t.pix.empty()) r.pixels(x.tex, t.pixW, t.pixH, t.pix);
        else r.icon(x.tex, 128, p.empty() ? icons.find("application-x-executable") : p);
      }
      bool hot = modes.mode() == Mode::Walk && look.kind == Hit::Tray && look.i == i;
      scene.picture(x.tex.id, trayPos(i) + V3{0, 0, .0135f}, {hot ? .066f : .056f, 0, 0}, {0, hot ? .066f : .056f, 0}, Scene::Lit, V3{1, 1, 1} * (hot ? 1.5f : 1));
    }
    if (trayTex.size() > tray.items().size() + 32) {
      for (auto& [k, x] : trayTex) glDeleteTextures(1, &x.tex.id);
      trayTex.clear();
    }
    GLuint vinyl = music.disc(r).id;
    auto sleeveOf = [&](int i, const Music::Song& s) {
      Pose q = sleeve(i);
      V3 n = cross(q.r, q.u);
      if (i >= 0) scene.picture(vinyl, q.c + q.r * .062f, q.r * .143f, q.u * .143f, Scene::Lit);  // looks out of its sleeve
      scene.picture(music.cover(r, s).id, q.c + n * .0045f, q.r * (q.w / 2 - .002f), q.u * (q.h / 2 - .002f), Scene::Lit);
    };
    for (int i = 0; i < std::min(kRecords, int(music.records().size())); ++i)
      if (!onPlayer(i)) sleeveOf(i, music.records()[size_t(i)].songs[0]);
    if (music.on()) {
      float a = music.angle(), ca = .145f * std::cos(a), sa = .145f * std::sin(a);
      scene.picture(vinyl, kPlatter, {-ca, 0, -sa}, {-sa, 0, ca}, Scene::Lit);
      sleeveOf(-1, *music.song());
    }
    if (music.records().empty()) {
      auto t = r.text("Your records will stand here", 48, true);
      scene.picture(t.id, recordAt(2) - V3{.02f, .06f, 0}, {-.045f * float(t.w) / float(t.h), 0, 0}, {0, .045f, 0}, Scene::Lit);
    }
    V3 still = leafAt(1) - V3{.04f, 0, .065f}, leaf = leafAt(smooth(0, 1, slid));
    if (bool out = body.pos.z < kPatio.z; out) std::swap(still, leaf);  // the farther one first
    scene.picture(clock.id, kComputer + V3{.1265f, .285f, 0}, {0, 0, -.250f}, {0, .232f, 0}, Scene::Glass);
    for (V3 c : {still, leaf}) scene.picture(clock.id, c + V3{0, .02f, 0}, {kLeafW / 2 - .06f, 0, 0}, {0, kLeafH / 2 - .06f, 0}, Scene::Glass);
  }

  std::string prompt() const {
    if (modes.mode() != Mode::Walk || panelOpen()) return "";
    if (!captured) return "Click to look around, or use the arrow keys";
    if (int from = carried(); from >= 0) {
      if (look.kind != Hit::Slot) return "Look at a place for " + table.slots[from]->name + "     [M]  Leave it";
      if (look.i == from) return "[E]  Leave it here";
      if (look.i == SlotTable::kPile) return "[E]  Put it on the pile";
      return table.slots[look.i] ? "[E]  Swap with " + table.slots[look.i]->name : "[E]  Put it on " + SlotTable::label(look.i);
    }
    switch (look.kind) {
      case Hit::Tv: return "[E]  Use TV     [F]  Fullscreen    Scroll: volume";
      case Hit::Case: return "[E]  Start " + apps[look.i].name;
      case Hit::Bay: return bays[look.i].size() > kPerPage ? "Scroll for more" : "";
      case Hit::Slot:
        if (!table.slots[look.i]) return "";
        if (look.i == SlotTable::kPile && table.piled() > 1) return "[E]  Choose from " + std::to_string(table.piled()) + " apps     [M]  Move " + table.slots[look.i]->name + "     [X]  Close it";
        return "[E]  Show " + table.slots[look.i]->name + "     [M]  Move     [X]  Close";
      case Hit::Bazaar: return "[E]  Browse packages";
      case Hit::Player:
        if (!music.on()) return "[E]  Records and YouTube";
        return std::string("[E]  Records     [X]  ") + (music.playing() ? "Pause" : "Play") + "     [N]  Next     Scroll: volume";
      case Hit::Record: {
        if (look.i >= int(music.records().size())) return "";
        if (onPlayer(look.i)) return music.playing() ? "[E]  Pause     [N]  Next" : "[E]  Play     [N]  Next";
        auto& x = music.records()[size_t(look.i)];
        return "[E]  Play " + Music::brief(x.title, 44) + (x.songs.size() > 1 ? " (" + std::to_string(x.songs.size()) + " songs)" : "") + "     [X]  Remove";
      }
      case Hit::Sofa: return "[E]  Sit down";
      case Hit::Bench: return "[E]  Workbench";
      case Hit::Tray: return look.i < int(tray.items().size()) ? "[E]  " + tray.items()[size_t(look.i)].name() + "     [X]  Menu" : "";
      case Hit::Patio: return patioOpen ? "[E]  Close the door" : "[E]  Open the door";
      case Hit::Door: return session ? "[E]  Lock, log out or shut down" : "[E]  Leave";
      default: return "";
    }
  }
  void hud() {
    r.overlay(w, h);
    float s = std::max(1.f, float(h) / 900);
    auto line = [&](const std::string& t, float y) {
      auto x = r.text(t, int(20 * s), true);
      r.sprite(x.id, std::round((float(w) - float(x.w)) / 2), std::round(y), float(x.w), float(x.h));
    };
    if (modes.blend() == 0.f && !panelOpen()) {
      auto d = r.text("•", int(18 * s));
      r.sprite(d.id, float(w - d.w) / 2, float(h - d.h) / 2, float(d.w), float(d.h), .8f);
    }
    if (auto p = prompt(); !p.empty()) line(p, float(h) * .86f);
    if (modes.mode() == Mode::Focus && modes.blend() <= 1.f && !bazaar.isOpen() && !music.isOpen())
      line(opt.bareF ? "[Ctrl+Esc]  leave      [F]   fullscreen     [Ctrl+0-9]  switch" : "[Ctrl+Esc]  leave     [Super+F]  fullscreen     [Ctrl+0-9]  switch" + std::string(side[0].win || side[1].win ? "     [Super+←→]  move" : "") + "     [Super]  search", float(h) - 46 * s);
    std::erase_if(toasts, [](auto& t) { return now() >= t.until; });
    bazaar.draw(r, w, h), music.draw(r, w, h);
    float y = 24 * s;
    for (auto& t : toasts)
      if (t.always || modes.blend() < 2.f) line(t.text, y), y += 44 * s;
    if (search.open || !menu.items.empty()) {
      Renderer::Card k;
      k.typing = search.open && menu.items.empty();
      k.title = k.typing ? search.query : menu.title;
      k.sel = k.typing ? search.sel : menu.sel;
      if (k.typing) for (auto& f : search.found) k.rows.push_back(f.label);
      else for (auto& i : menu.items) k.rows.push_back(i.label);
      auto t = r.card(k, s);
      float y2 = k.typing ? float(h) * .20f : (float(h) - float(t.h)) / 2;
      cardDrawn = t, cardX = std::round((float(w) - float(t.w)) / 2), cardY = std::round(y2);
      r.sprite(t.id, cardX, cardY, float(t.w), float(t.h));
    }
    glDisable(GL_BLEND);
  }

  void shutdown() {
    if (!gl) { SDL_Quit(); return; }
    music.shutdown();
    modes.leave();
    for (int i = 0; i < SlotTable::kSlots; ++i) closeSlot(i);
    double end = now() + 2;  // give apps a moment to save and exit
    while (now() < end && table.find([](auto&) { return true; }) >= 0) {
      wl.dispatch();
      reap();
      SDL_Delay(10);
    }
    for (int sig : {SIGTERM, SIGKILL}) {  // no app may outlive the desktop; each leads its own process group
      bool any = false;
      for (auto& s : table.slots)
        if (s && s->pid > 0 && s->exitedAt < 0 && !s->argv.empty()) any |= !kill(-s->pid, sig);
      if (!any) break;
      for (int i = 0; i < 50; ++i) reap(), SDL_Delay(10);
    }
    for (pid_t p : helpers) if (p > 0) kill(-p, SIGTERM);
  }

  // ---- scripted runs (tests) ------------------------------------------------------------------
  std::deque<std::string> script;
  std::vector<std::string> shots;
  double resumeAt = 0, waitStart = -1;

  // bench SECONDS: CPU and GPU time per frame, and the app's own frame rate.
  struct Bench {
    double until = 0, start = 0;
    uint64_t commits = 0;
    GLuint query = 0;
    bool open = false;
    std::vector<double> cpu, gpu;
  } bench;
  void benchBegin() {
    if (!bench.until) return;
    if (!bench.query) glGenQueries(1, &bench.query);
    bench.start = now();
    glBeginQuery(GL_TIME_ELAPSED_EXT, bench.query);
    bench.open = true;
  }
  void benchEnd() {
    if (!bench.open) return;
    bench.open = false;
    glEndQuery(GL_TIME_ELAPSED_EXT);
    bench.cpu.push_back((now() - bench.start) * 1000);
    GLuint ns = 0;
    glGetQueryObjectuiv(bench.query, GL_QUERY_RESULT, &ns);  // stalls, but after the CPU time was taken
    bench.gpu.push_back(ns / 1e6);
    if (now() < bench.until) return;
    auto show = [](const char* n, std::vector<double> v) {
      std::sort(v.begin(), v.end());
      std::printf(" %s median %.2f ms, p99 %.2f ms;", n, v[v.size() / 2], v[v.size() * 99 / 100]);
    };
    WindowInfo i;
    wl.info(table.activeWindow(), &i);
    std::printf("bench %dx%d, TV %dx%d, %s:", w, h, opt.tvW, opt.tvH, state().substr(0, 10).c_str());
    show("cpu", bench.cpu);
    show("gpu", bench.gpu);
    std::printf(" %zu frames, app drew %llu\n", bench.cpu.size(), static_cast<unsigned long long>(i.commits - bench.commits));
    std::fflush(stdout);
    bench.cpu.clear(), bench.gpu.clear();
    bench.until = 0;
  }

  void tap(SDL_Scancode sc) { key(sc, true); key(sc, false); }
  static SDL_Scancode named(const std::string& n) {
    if (n == "ctrl") return SDL_SCANCODE_LCTRL;
    if (n == "super") return SDL_SCANCODE_LGUI;
    if (n == "alt") return SDL_SCANCODE_LALT;
    if (n == "shift") return SDL_SCANCODE_LSHIFT;
    return SDL_GetScancodeFromName(n.c_str());
  }
  std::string state() {
    const char* m[] = {"walk", "focus", "full"};
    int wins = 0, used = 0;
    for (auto& s : table.slots) used += bool(s), wins += s && s->window;
    WindowInfo i;
    wl.info(shown(), &i);
    SDL_Rect at{};
    SDL_GetDisplayBounds(SDL_GetDisplayForWindow(win), &at);
    std::ostringstream o;
    o << "mode=" << m[int(modes.mode())] << " active=" << table.active + 1 << " slots=" << used << " windows=" << wins << " pile=" << table.piled()
      << " dmabuf=" << i.dmabuf << " x11=" << i.x11 << " locked=" << wl.pointerLocked() << " bazaar=" << bazaar.state() << " seated=" << seated << " left=" << table.on(-1) + 1 << " right=" << table.on(1) + 1 << " keys=" << table.at << " at=" << at.x << "," << at.y << " music=" << music.state() << " title=" << i.title;
    return o.str();
  }
  void runScript() {
    while (!script.empty() && now() >= resumeAt && !quit) {
      stir();
      std::istringstream in(script.front());
      std::string cmd, rest;
      in >> cmd;
      std::getline(in >> std::ws, rest);
      std::istringstream arg(rest);
      if (cmd == "until") {  // until key=value: poll for up to 20 s
        if (waitStart < 0) waitStart = now();
        if ((" " + state() + " ").find(" " + rest + (rest.starts_with("title=") ? "" : " ")) == std::string::npos) {
          if (now() - waitStart > 20) fail("timed out: " + rest + " | " + state());
          return;
        }
        waitStart = -1;
      } else if (cmd == "wait") {
        resumeAt = now() + std::stod(rest) / 1000;
      } else if (cmd == "run") {
        std::vector<std::string> a;
        DesktopApp d;
        d.exec = rest;
        launch(rest.substr(0, rest.find(' ')), execToArgv(d));
      } else if (cmd == "app") {
        auto it = std::find_if(apps.begin(), apps.end(), [&](auto& a) { return a.id == rest; });
        if (it == apps.end()) fail("no such app " + rest);
        else launchApp(*it);
      } else if (cmd == "stand") {
        arg >> body.pos.x >> body.pos.z >> body.yaw >> body.pitch;
        seated = false, glide.t = 1;
        body.pos.y = 1.65f + floorAt(body.pos.x, body.pos.z);
        look = pick(body.pos, body.forward());
      } else if (cmd == "hour") {  // time of day for the light
        hour = std::stof(rest);
      } else if (cmd == "yaw") {  // passes when we look in a direction between the two
        float lo, hi;
        arg >> lo >> hi;
        if (body.yaw < lo || body.yaw > hi) fail("yaw is " + std::to_string(body.yaw) + ", not " + rest);
      } else if (cmd == "deep") {  // the same for how far into the room we stand: the TV wall is at -4
        float lo, hi;
        arg >> lo >> hi;
        if (body.pos.z < lo || body.pos.z > hi) fail("stands at " + std::to_string(body.pos.z) + ", not " + rest);
      } else if (cmd == "press") {
        std::vector<SDL_Scancode> ks;
        for (std::string k; std::getline(arg, k, '+');) ks.push_back(named(k));
        if (std::count(ks.begin(), ks.end(), SDL_SCANCODE_UNKNOWN)) fail("unknown key in: " + rest);
        for (auto k : ks) key(k, true);
        for (auto it = ks.rbegin(); it != ks.rend(); ++it) key(*it, false);
      } else if (cmd == "hold" || cmd == "release") {
        key(named(rest), cmd == "hold");
      } else if (cmd == "type") {
        for (char c : rest) {
          SDL_Keymod m = 0;
          SDL_Scancode sc = SDL_GetScancodeFromKey(SDL_Keycode(c), &m);
          if (m & SDL_KMOD_SHIFT) key(SDL_SCANCODE_LSHIFT, true);
          tap(sc);
          if (m & SDL_KMOD_SHIFT) key(SDL_SCANCODE_LSHIFT, false);
        }
      } else if (cmd == "mouse") {
        float x, y;
        arg >> x >> y;
        if (panelOpen()) hover(x * float(w), y * float(h));
        else pointer(x * float(w), y * float(h));
      } else if (cmd == "pictures") {  // passes when the room was drawn that often since the last time this was asked
        int lo, hi;
        arg >> lo >> hi;
        if (roomCount < lo || roomCount > hi) fail("drew the room " + std::to_string(roomCount) + " times, not " + rest);
        roomCount = 0;
      } else if (cmd == "monitor") {  // the pointer goes to -1, 0 or 1
        over = std::stoi(rest);
      } else if (cmd == "rel") {
        float x, y;
        arg >> x >> y;
        wl.pointerRelative(x, y, ms());
      } else if (cmd == "click") {
        button(1, true);
        button(1, false);
      } else if (cmd == "shot") {
        shots.push_back(rest);
        script.pop_front();
        return;  // capture before anything else changes
      } else if (cmd == "state") {
        std::printf("%s\n", state().c_str());
        std::fflush(stdout);
      } else if (cmd == "found") {  // passes when the selected search result starts with the text
        if (!search.open || search.found.empty() || !search.found[size_t(search.sel)].label.starts_with(rest))
          fail("search shows: " + (search.found.empty() ? "nothing" : search.found[size_t(search.sel)].label));
      } else if (cmd == "point") {  // over a panel, in its own units
        float x, y;
        arg >> x >> y;
        float s2 = std::min(float(h) / 860, float(w) / 1220);
        hover((float(w) - 1120 * s2) / 2 + x * s2, (float(h) - 700 * s2) / 2 + y * s2);
      } else if (cmd == "look") {  // passes when the crosshair prompt contains the text
        if (prompt().find(rest) == std::string::npos) fail("prompt is: " + prompt());
      } else if (cmd == "down" || cmd == "up") {
        button(1, cmd == "down");
      } else if (cmd == "toast") {  // passes when a toast containing the text is visible
        if (std::none_of(toasts.begin(), toasts.end(), [&](auto& t) { return t.text.find(rest) != std::string::npos; })) fail("no toast: " + rest);
      } else if (cmd == "close") {
        if (table.active >= 0) closeSlot(table.active);
      } else if (cmd == "sh") {
        if (std::system(rest.c_str())) fail("command failed: " + rest);
      } else if (cmd == "bench") {
        WindowInfo i;
        wl.info(table.activeWindow(), &i);
        bench.commits = i.commits;
        bench.until = now() + std::stod(rest);
        resumeAt = bench.until + .2;
      } else if (cmd == "quit") {
        quit = true;
      } else {
        fail("unknown script command " + cmd);
      }
      script.pop_front();
    }
    if (script.empty()) quit = true;
  }
};

}  // namespace

int main(int argc, char** argv) {
  signal(SIGPIPE, SIG_IGN);
  Cabin::Options o;
  auto size = [](const char* s, int* w, int* h) { return std::sscanf(s, "%dx%d", w, h) == 2 && *w >= 320 && *h >= 200 && *w <= 16384 && *h <= 16384; };
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    bool more = i + 1 < argc, ok = true;
    if (a == "--fullscreen") o.fullscreen = true;
    else if (a == "--bare-f") o.bareF = true;
    else if (a == "--sides") o.sides = true;
    else if (a == "--tv" && more) ok = size(argv[++i], &o.tvW, &o.tvH);
    else if (a == "--window" && more) ok = size(argv[++i], &o.w, &o.h);
    else if (a == "--script" && more) o.script = argv[++i];
    else ok = false;
    if (!ok) {
      std::fprintf(stderr, "usage: cabin [--fullscreen] [--tv WxH] [--window WxH] [--bare-f] [--sides] [--script FILE]\n");
      return 2;
    }
  }
  return std::make_unique<Cabin>()->run(o);
}
