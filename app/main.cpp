// Cabin: a desktop you walk around in. Ties together SDL (window and input), the
// renderer, the mode state machine, the coffee table and the nested compositor.
#include <SDL3/SDL.h>
#include <pango/pangocairo.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>

#include "compositor.h"
#include "desktop.h"
#include "hostkeys.h"
#include "icons.h"
#include "modes.h"
#include "notify.h"
#include "render.h"
#include "search.h"
#include "slots.h"
#include "tray.h"

using namespace cabin;
extern char** environ;

namespace {

// Room layout in metres: x right, y up, -z towards the TV wall.
constexpr float kLook = .0022f;  // radians per unit of mouse movement
constexpr float kX0 = -6.5f, kX1 = 6.5f, kZ0 = -4, kZ1 = 4.2f, kCeil = 2.9f, kFov = 1.1f;
constexpr float kTvW = 2.8f, kTvH = kTvW * 9 / 16;
constexpr V3 kTv{0, 1.72f, kZ0 + 0.16f};
constexpr float kBayW = 1.06f, kShelfZ = -2.95f, kShelfX = kX0 + 0.36f;
constexpr int kCols = 6, kRows = 5, kPerPage = kCols * kRows;
constexpr V3 kOak{0.66f, 0.46f, 0.30f}, kDark{0.45f, 0.30f, 0.20f}, kWall{0.86f, 0.83f, 0.78f}, kSofa{0.82f, 0.78f, 0.70f};
constexpr V3 kGreen{0.25f, 0.95f, 0.5f}, kBlack{0.07f, 0.07f, 0.08f};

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

struct Solid { float x0, z0, x1, z1; };
const Solid kSolids[] = {
    {kX0, kShelfZ - .1f, kShelfX + .05f, kShelfZ + kBayW * 6 + .1f},  // shelf
    {-1.75f, kZ0, 1.75f, kZ0 + .5f},                                  // TV stand
    {3.5f, kZ0, kX1, -1.55f},                                         // bazaar
    {5.35f, .2f, kX1, kZ1}, {3.9f, 3.35f, kX1, kZ1},                  // workbench
    {-.95f, -.55f, .95f, .35f},                                       // coffee table
    {-1.95f, .95f, 1.95f, 1.75f}, {-1.95f, -.3f, -1.25f, 1.75f},      // sofa
    {kX0, kZ0 - .1f, -5.3f, kZ0 + .1f}, {-3.1f, kZ0 - .1f, kX1, kZ0 + .1f},  // back wall, patio gap
    {kX0, kZ1 - .1f, -4.7f, kZ1 + .1f}, {-3.1f, kZ1 - .1f, kX1, kZ1 + .1f},  // front wall, door gap
};

float floorAt(float x, float z) {
  float in = std::min({x + 2.8f, 2.8f - x, z + 1.9f, 2.1f - z});
  return in < 0 ? 0 : in < .35f ? -.18f : -.36f;
}

enum class Hit { None, Tv, Case, Bay, Slot, Bazaar, Bench, Door, Tray };
enum class Leave { None, Logout, Restart, Shutdown };
struct Target { Hit kind = Hit::None; int i = 0; };

struct Metrics {
  float cpu = 0, ram = 0, gpu = -1;
  unsigned long long idle0 = 0, total0 = 0;
  std::string gpuPath;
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
  }
};

class Cabin {
 public:
  struct Options {
    int tvW = 0, tvH = 0, w = 1600, h = 900;  // tv 0x0: match the monitor
    bool fullscreen = false, bareF = false;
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
      draw();
      benchEnd();
      for (auto& p : shots)
        if (!savePng(p, w, h)) fail("cannot write " + p);
      shots.clear();
      SDL_GL_SwapWindow(win);
    }
    shutdown();
    if (after == Leave::Restart) power("reboot");
    if (after == Leave::Shutdown) power("poweroff");
    return exitCode;
  }

 private:
  SDL_Window* win = nullptr;
  SDL_GLContext gl = nullptr;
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
  bool appInput() const { return modes.appHasInput() && !search.open && menu.items.empty(); }
  std::vector<pid_t> helpers;       // password prompt agent
  std::vector<WindowId> sysWins;    // its windows, shown on the TV above any app
  struct Item { std::string label; std::function<void()> act; };
  struct { std::string title; std::vector<Item> items; int sel = 0; } menu;
  Leave leaving = Leave::None, refused = Leave::None, after = Leave::None;
  double leaveBy = 0;
  Renderer::Tex clock;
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
    if (toasts.size() > 4) toasts.pop_front();
    std::fprintf(stderr, "cabin: %s\n", s.c_str());
  }
  // What the TV shows and where input goes.
  WindowId shown() const { return sysWins.empty() ? table.activeWindow() : sysWins.back(); }
  void fail(const std::string& s) {
    std::fprintf(stderr, "cabin: FAILED: %s\n", s.c_str());
    exitCode = 1;
    quit = true;
  }

  bool init() {
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");  // DMA-BUF import needs EGL, not GLX
    SDL_SetHint(SDL_HINT_APP_ID, "cabin-desktop");
    if (!SDL_Init(SDL_INIT_VIDEO)) { fail(SDL_GetError()); return false; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    if (opt.script.empty()) {
      SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
      SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 4);
    }
    win = SDL_CreateWindow("Cabin", opt.w, opt.h, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (opt.fullscreen ? SDL_WINDOW_FULLSCREEN : 0));
    gl = win ? SDL_GL_CreateContext(win) : nullptr;
    if (!gl) { fail(SDL_GetError()); return false; }
    SDL_GL_SetSwapInterval(1);
    std::fprintf(stderr, "cabin: GPU %s\n", glGetString(GL_RENDERER));

    std::error_code ec;
    root = std::filesystem::canonical("/proc/self/exe", ec).parent_path().parent_path();
    std::string err;
    if (!opt.tvW) SDL_GetWindowSizeInPixels(win, &opt.tvW, &opt.tvH);
    if (session && opt.fullscreen) SDL_SyncWindow(win), SDL_GetWindowSizeInPixels(win, &opt.tvW, &opt.tvH);
    int refresh = 60000;
    if (auto* m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(win)); m && m->refresh_rate > 0) refresh = int(m->refresh_rate * 1000);
    CompositorEvents ev;
    ev.mapped = [this](WindowId id, pid_t pid) { onMapped(id, pid); };
    ev.unmapped = [this](WindowId id) { onUnmapped(id); };
    hostKeys.init(static_cast<wl_display*>(SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr)));
    if (!r.init(&err) || !wl.init(opt.tvW, opt.tvH, refresh, hostKeys.keymap, ev, &err)) { fail(err); return false; }
    std::fprintf(stderr, "cabin: WAYLAND_DISPLAY=%s DISPLAY=%s, dmabuf %s, keyboard layout %s\n", wl.socketName().c_str(), wl.x11Display().c_str(),
                 wl.dmabufSupported() ? "on" : "off (software copies)", hostKeys.keymap.empty() ? "from XKB_DEFAULT_*" : "from the host");

    if (session || privateBus) {  // nested without run.sh, the bus belongs to the host desktop
      std::string vars = " WAYLAND_DISPLAY=" + wl.socketName() + " DISPLAY=" + wl.x11Display() + " XAUTHORITY='" + wl.x11Auth() + "' XDG_CURRENT_DESKTOP=Cabin XDG_SESSION_TYPE=wayland";
      // Portals and other services start only once they can find the TV.
      helper({"sh", "-c", privateBus ? "dbus-update-activation-environment" + vars
                                     : "dbus-update-activation-environment --systemd" + vars + "; systemctl --user start cabin-session.target"});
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
    r.paint(idle, 1280, 720, [&](cairo_t* c) {
      cairo_pattern_t* g = cairo_pattern_create_radial(640, 300, 40, 640, 360, 800);
      cairo_pattern_add_color_stop_rgb(g, 0, .07, .30, .28);
      cairo_pattern_add_color_stop_rgb(g, 1, .01, .05, .06);
      cairo_set_source(c, g);
      cairo_paint(c);
      cairo_pattern_destroy(g);
      PangoLayout* l = pango_cairo_create_layout(c);
      pango_layout_set_markup(l, "<span font='Sans Bold 34'>Nothing playing</span>\n<span font='Sans 19'>Pick a case from the shelf on the left wall</span>", -1);
      pango_layout_set_width(l, 1280 * PANGO_SCALE);
      pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
      cairo_set_source_rgb(c, .85, .97, .93);
      cairo_move_to(c, 0, 300);
      pango_cairo_show_layout(c, l);
      g_object_unref(l);
    });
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
    look = {};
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

  void startSlot(int i) {
    while (table.slots[i] && !table.slots[i]->pid && !table.slots[i]->argv.empty()) {
      pid_t pid = spawn(*table.slots[i]);
      if (pid > 0) { table.slots[i]->pid = pid; return; }
      table.remove(i);  // may promote another case, which then gets its turn
    }
  }
  void freeSlot(int i) {
    if (table.remove(i)) startSlot(i);
    if (table.active < 0 && sysWins.empty()) modes.leave();  // a promoted app may still be loading; wait for it
  }

  void launch(std::string name, std::vector<std::string> argv, std::string dir = "", std::string icon = "") {
    if (argv.empty()) { say("Cannot run " + name + ": bad Exec line"); return; }
    AppCase c;
    c.name = name;
    c.argv = std::move(argv);
    c.dir = std::move(dir);
    c.icon = icons.find(icon);
    int i = table.place(std::move(c));
    if (i < 0) { say("Table is full: " + name + " will start when a slot frees up"); return; }
    table.show(i);
    startSlot(i);
    if (table.slots[i]) say("Starting " + name + " in slot " + std::to_string(i + 1));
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
    table.place(c);  // if the table is full it joins the waiting pile, where it can be seen
  }
  void onUnmapped(WindowId id) {
    if (std::erase(sysWins, id)) {
      if (!shown() && table.active < 0) modes.leave();
      return;
    }
    std::erase_if(table.waiting, [&](const AppCase& c) { return c.window == id; });
    int i = table.find([&](const AppCase& c) { return c.window == id; });
    if (i < 0) return;
    auto& s = *table.slots[i];
    s.window = 0;
    s.goneAt = now();
    // Games often open their real window before closing the first one.
    auto next = std::find_if(table.waiting.begin(), table.waiting.end(), [&](const AppCase& c) { return c.window && c.pid == s.pid; });
    if (next == table.waiting.end()) return;
    s.window = next->window;
    s.goneAt = -1;
    table.waiting.erase(next);
  }
  void reap() {
    for (pid_t p; (p = waitpid(-1, nullptr, WNOHANG)) > 0;)
      for (auto& s : table.slots) if (s && s->pid == p) s->exitedAt = now();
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
    switch (e.type) {
      case SDL_EVENT_QUIT: quit = true; break;
      case SDL_EVENT_WINDOW_FOCUS_LOST:
        std::fill(std::begin(held), std::end(held), false);
        wl.focus(0);
        break;
      case SDL_EVENT_KEY_DOWN:
      case SDL_EVENT_KEY_UP:
        if (!e.key.repeat) key(e.key.scancode, e.key.down);  // clients do their own repeat
        break;
      case SDL_EVENT_MOUSE_MOTION: {
        float dx = e.motion.xrel, dy = e.motion.yrel;
        if (SDL_GetWindowRelativeMouseMode(win)) lastAt = {-1, -1};
        else {
          dx = lastAt.x < 0 ? 0 : e.motion.x - lastAt.x, dy = lastAt.x < 0 ? 0 : e.motion.y - lastAt.y;
          lastAt = {e.motion.x, e.motion.y};
        }
        lastMove = now();
        if (modes.mode() == Mode::Walk) {
          if (captured) turn(dx * kLook, -dy * kLook);
        } else if (appInput()) {
          wl.pointerRelative(dx, dy, ms());
          if (!wl.pointerLocked()) pointer(e.motion.x * SDL_GetWindowPixelDensity(win), e.motion.y * SDL_GetWindowPixelDensity(win));
        } else {
          pointer(e.motion.x * SDL_GetWindowPixelDensity(win), e.motion.y * SDL_GetWindowPixelDensity(win));
        }
        break;
      }
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_UP: button(e.button.button, e.button.down); break;
      case SDL_EVENT_MOUSE_WHEEL: wheel(e.wheel.integer_x, -e.wheel.integer_y); break;
      default: break;
    }
  }
  // A pointer that only has positions stops at the screen edge. Keep turning while it
  // rests there, but not forever: it may have left for another window or machine.
  void edgeTurn(float dt) {
    if (!hostKeys.positionsOnly() || lastAt.x < 0 || SDL_GetKeyboardFocus() != win || now() - lastMove > 4) return;
    int ww, wh;
    SDL_GetWindowSize(win, &ww, &wh);
    auto push = [](float p, float size) {
      float m = size * .07f;
      return p < m ? (p - m) / m : p > size - m ? (p - size + m) / m : 0.f;
    };
    float px = push(lastAt.x, float(ww)), py = push(lastAt.y, float(wh));
    if (!px && !py) return;
    if (modes.mode() == Mode::Walk) turn(px * 2.2f * dt, -py * 1.2f * dt);
    else wl.pointerRelative(px * 1000 * dt, py * 550 * dt, ms());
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
    if (!menu.items.empty()) { menuKey(sc); return; }
    if (search.open) { searchKey(sc); return; }
    KeyPress k;
    k.ctrl = held[SDL_SCANCODE_LCTRL] || held[SDL_SCANCODE_RCTRL];
    k.super = held[SDL_SCANCODE_LGUI] || held[SDL_SCANCODE_RGUI];
    // Letters by layout, so E and F stay E and F on AZERTY or Dvorak.
    SDL_Keycode kc = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    if (kc == SDLK_E) k.key = Key::E;
    else if (kc == SDLK_F) k.key = Key::F;
    else if (sc == SDL_SCANCODE_ESCAPE) k.key = Key::Escape;
    else if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_5) k.key = Key::Digit, k.digit = sc - SDL_SCANCODE_1 + 1;
    Mode before = modes.mode();
    syncFocus();  // a window may have appeared since the last frame
    switch (modes.press(k, look.kind == Hit::Tv)) {
      case Verdict::App: if (ev) wl.key(ev, true, ms()); break;
      case Verdict::Slot: table.show(k.digit - 1); break;
      case Verdict::Consumed: break;
      case Verdict::World:
        if (k.key == Key::E) interact();
        else if (k.key == Key::Digit && k.ctrl) table.show(k.digit - 1);
        else if (k.key == Key::Escape && !k.ctrl) captured = !captured;
        else if (kc == SDLK_SLASH) toggleSearch();
        else if (sc == SDL_SCANCODE_X && look.kind == Hit::Tray) tray.openMenu(size_t(look.i));
        else if (sc == SDL_SCANCODE_X && look.kind == Hit::Slot) closeSlot(look.i);
        break;
    }
    if (before == Mode::Walk && modes.mode() != Mode::Walk) {
      std::erase_if(toasts, [](auto& t) { return !t.always; });  // keep the app's picture clear
      SDL_WarpMouseInWindow(win, float(w) / 2 / SDL_GetWindowPixelDensity(win), float(h) / 2 / SDL_GetWindowPixelDensity(win));
      mx = float(w) / 2, my = float(h) / 2;
    }
    syncFocus();
  }

  // ---- type to find --------------------------------------------------------------
  void toggleSearch() {
    if (!menu.items.empty()) { menu.items.clear(); return; }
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
      add("Bazaar: install \"" + search.query + "\"", search.query, "", -95, [this, q = search.query] { launchInTerminal("Bazaar", {root + "/scripts/bazaar.sh", q}, "", "system-software-install"); goToTv(); });
      auto act = [&](const char* n, std::function<void()> fn) { add(n, n, "", -5, std::move(fn)); };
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
  void searchKey(SDL_Scancode sc) {
    bool shift = held[SDL_SCANCODE_LSHIFT] || held[SDL_SCANCODE_RSHIFT];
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
      SDL_Keycode kc = SDL_GetKeyFromScancode(sc, shift ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE, false);
      if (kc < 32 || kc == 127 || (kc & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK)) || search.query.size() > 60) return;
      char u[8];
      *SDL_UCS4ToUTF8(kc, u) = 0;
      search.query += u;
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
    leaving = k;
    refused = Leave::None;
    leaveBy = now() + 8;
    for (auto& c : table.waiting) if (c.window) wl.close(c.window);
    std::erase_if(table.waiting, [](auto& c) { return !c.window; });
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
    switch (look.kind) {
      case Hit::Case: launchApp(apps[look.i]); break;
      case Hit::Slot: table.show(look.i); break;
      case Hit::Bazaar: launchInTerminal("Bazaar", {root + "/scripts/bazaar.sh"}); break;
      case Hit::Bench: benchMenu(); break;
      case Hit::Door: doorMenu(); break;
      case Hit::Tray: tray.activate(size_t(look.i)); break;
      default: break;
    }
  }

  float fitDistance() const {  // where the TV exactly fills the tighter screen axis
    float t = std::tan(kFov / 2);
    return std::max(kTvH / (2 * t), kTvW / (2 * t * float(w) / float(h)));
  }
  float tvDistance() const { return fitDistance() * mix(1 / .86f, 1, std::clamp(modes.blend() - 1, 0.f, 1.f)); }

  // Monitor pixel -> TV plane -> Wayland window pixel.
  void pointer(float x, float y) {
    mx = x, my = y;
    if (!appInput() || !shown()) return;
    float t = std::tan(kFov / 2) * tvDistance(), a = float(w) / float(h);
    float u = .5f + (x / float(w) * 2 - 1) * a * t / kTvW;
    float v = .5f + (y / float(h) * 2 - 1) * t / kTvH;
    if (u < 0 || v < 0 || u >= 1 || v >= 1) wl.pointerLeave();
    else wl.pointerMotion(u * float(opt.tvW), v * float(opt.tvH), ms());
  }
  void button(int b, bool down) {
    if (down) superAlone = false;
    if (!menu.items.empty() && modes.mode() != Mode::Walk) {
      if (down && b == 1) menuPick(menu.sel);
      else if (down) menu.items.clear();
      return;
    }
    static const uint32_t map[] = {0, 0x110, 0x112, 0x111, 0x113, 0x114};  // BTN_LEFT, MIDDLE, RIGHT, SIDE, EXTRA
    if (modes.mode() == Mode::Walk) {
      if (down && b == 1) {
        if (!menu.items.empty()) menuPick(menu.sel);
        else if (!captured) captured = true;
        else interact();
      }
    } else if (b < 6 && (appInput() || !down)) {
      wl.pointerButton(map[b], down, ms());
    }
  }
  void wheel(int dx, int dy) {
    if (!menu.items.empty()) { if (dy) menuMove(dy > 0 ? 1 : -1); return; }
    if (search.open) return;
    if (appInput()) { wl.pointerAxis(dx, dy, ms()); return; }
    if (look.kind == Hit::Tv && dy) volume(dy < 0 ? "set-volume -l 1.0 @DEFAULT_AUDIO_SINK@ 5%+" : "set-volume @DEFAULT_AUDIO_SINK@ 5%-");
    int bay = look.kind == Hit::Bay ? look.i : look.kind == Hit::Case ? int(apps[look.i].shelf) : -1;
    if (bay < 0) return;
    int pages = std::max(1, (int(bays[bay].size()) + kPerPage - 1) / kPerPage);
    page[bay] = std::clamp(page[bay] + dy, 0, pages - 1);
  }

  void syncFocus() {
    WindowId want = appInput() ? shown() : 0;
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
      if (double x, y; wl.takeCursorHint(&x, &y)) {  // back to where the game left it
        float t = std::tan(kFov / 2) * tvDistance(), a = float(w) / float(h), d = SDL_GetWindowPixelDensity(win);
        mx = ((float(x) / float(opt.tvW) - .5f) * kTvW / (a * t) + 1) / 2 * float(w);
        my = ((float(y) / float(opt.tvH) - .5f) * kTvH / t + 1) / 2 * float(h);
        SDL_WarpMouseInWindow(win, mx / d, my / d);
      }
    }
    wasLocked = locked;
    const Cursor& c = wl.cursor();
    Cursor::Kind kind = app ? c.kind : Cursor::Default;
    if (locked || (modes.mode() == Mode::Walk && captured)) kind = Cursor::Hidden;  // not always locked for real, see canLock()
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
  static V3 slotPos(int i) { return {-.62f + float(i) * .31f, .13f, -.02f}; }

  // Tray icons stand on the TV bench, either side of the soundbar.
  static V3 trayPos(int i) { return {(i < 4 ? .84f : -1.38f) + float(i % 4) * .18f, .57f, kZ0 + .34f}; }

  Target pick(V3 o, V3 d) const {
    Target best;
    float bt = 1e9f;
    auto test = [&](Hit k, int i, V3 c, V3 s, float range, float bias = 0) {
      float t;
      if (Aabb{c - s * .5f, c + s * .5f}.hit(o, d, &t) && t < range && t - bias < bt) best = {k, i}, bt = t - bias;
    };
    test(Hit::Tv, 0, kTv, {kTvW + .1f, kTvH + .1f, .12f}, 7);
    test(Hit::Bazaar, 0, {5, 1.3f, -2.8f}, {3, 2.6f, 2.4f}, 2.5f);
    test(Hit::Door, 0, {-3.9f, 1.2f, kZ1 + .1f}, {1.6f, 2.4f, .2f}, 2.5f);
    test(Hit::Bench, 0, {5.9f, 1.2f, 2.2f}, {1.2f, 1.4f, 4}, 2.5f);
    for (int i = 0; i < std::min(8, int(tray.items().size())); ++i) test(Hit::Tray, i, trayPos(i), {.15f, .15f, .1f}, 4.5f, .3f);
    for (int b = 0; b < kShelves; ++b) {
      test(Hit::Bay, b, {kX0 + .18f, 1.4f, kShelfZ + kBayW * (float(b) + .5f)}, {.36f, 2.6f, kBayW}, 3.2f);
      for (int n = 0; n < kPerPage && page[b] * kPerPage + n < int(bays[b].size()); ++n)
        test(Hit::Case, bays[b][page[b] * kPerPage + n], casePos(b, n), {.06f, .24f, .15f}, 3.2f, .1f);
    }
    for (int i = 0; i < SlotTable::kSlots; ++i)
      if (table.slots[i]) test(Hit::Slot, i, slotPos(i), {.26f, .12f, .34f}, 3, .05f);
    return best;
  }

  void update(float dt) {
    SDL_GetWindowSizeInPixels(win, &w, &h);
    modes.tick(dt);
    bool walk = modes.mode() == Mode::Walk;
    bool steer = (walk && captured) || (appInput() && wl.pointerLocked());  // movement matters, not position
    bool grab = steer && hostKeys.canLock() && SDL_GetKeyboardFocus() == win;
    if (SDL_GetWindowRelativeMouseMode(win) != grab) SDL_SetWindowRelativeMouseMode(win, grab), lastAt = {-1, -1};
    if (steer && menu.items.empty() && !search.open) edgeTurn(dt);
    if (SDL_GetWindowKeyboardGrab(win) == walk) SDL_SetWindowKeyboardGrab(win, !walk);  // host shortcuts go to us
    if (walk && menu.items.empty() && !search.open) {
      float f = float(held[SDL_SCANCODE_W] - held[SDL_SCANCODE_S]), s = float(held[SDL_SCANCODE_D] - held[SDL_SCANCODE_A]);
      if (float n = std::hypot(f, s); n > 0) {
        float v = (held[SDL_SCANCODE_LSHIFT] ? 4.6f : 2.6f) * dt / n, sy = std::sin(body.yaw), cy = std::cos(body.yaw);
        tryMove((sy * f + cy * s) * v, 0);  // one axis at a time slides along walls
        tryMove(0, (-cy * f + sy * s) * v);
      }
      float lx = float(held[SDL_SCANCODE_RIGHT] - held[SDL_SCANCODE_LEFT]), ly = float(held[SDL_SCANCODE_UP] - held[SDL_SCANCODE_DOWN]);
      turn(lx * 2 * dt, ly * 1.2f * dt);
      look = pick(body.pos, body.forward());
    }
    body.pos.y = mix(body.pos.y, 1.65f + floorAt(body.pos.x, body.pos.z), std::min(1.f, dt * 10));
    hostKeys.poll();
    notifier.poll();
    tray.poll();
    checkLeaving();
    syncFocus();
    syncCursor();
    if (modes.mode() == Mode::Full && !modes.settled()) pointer(mx, my);
    if (now() >= nextSample) {
      nextSample = now() + 1;
      metrics.sample();
      paintPanel();
      paintClock();
      checkShelf();
      bool want = shown() && wl.keepsAwake(shown());  // a video on the TV holds off the lock screen
      if (want != awake) {
        if (want) SDL_DisableScreenSaver();
        else SDL_EnableScreenSaver();
        awake = want;
      }
      for (int i = 0; i < SlotTable::kSlots; ++i)  // hidden apps tick at 1 Hz instead of stalling
        if (table.slots[i] && table.slots[i]->window && table.slots[i]->window != shown()) wl.frameDone(table.slots[i]->window, ms());
    }
  }
  void tryMove(float dx, float dz) {
    constexpr float R = .25f;
    float x = std::clamp(body.pos.x + dx, kX0 + R, kX1 - R), z = std::clamp(body.pos.z + dz, -7.2f, 6.2f);
    if (z < kZ0 || z > kZ1) x = std::clamp(x, -5.6f, -2.8f);  // patio deck and porch
    for (auto& s : kSolids)
      if (x > s.x0 - R && x < s.x1 + R && z > s.z0 - R && z < s.z1 + R) return;
    body.pos.x = x, body.pos.z = z;
  }

  void paintPanel() {
    r.paint(panel, 512, 288, [&](cairo_t* c) {
      cairo_set_source_rgb(c, .02, .06, .05);
      cairo_paint(c);
      cairo_select_font_face(c, "monospace", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
      cairo_set_font_size(c, 34);
      int y = 66;
      for (auto [n, v] : {std::pair{"CPU", metrics.cpu}, std::pair{"RAM", metrics.ram}, std::pair{"GPU", metrics.gpu}}) {
        cairo_set_source_rgb(c, .3, 1, .6);
        cairo_move_to(c, 24, y);
        cairo_show_text(c, n);
        cairo_set_source_rgb(c, .07, .2, .14);
        cairo_rectangle(c, 110, y - 26, 260, 28);
        cairo_fill(c);
        char t[16] = "n/a";
        if (v >= 0) {
          cairo_set_source_rgb(c, v > .85f ? 1 : .2, v > .85f ? .4 : .85, .4);
          cairo_rectangle(c, 110, y - 26, 260 * v, 28);
          cairo_fill(c);
          std::snprintf(t, sizeof t, "%3.0f%%", v * 100);
        }
        cairo_set_source_rgb(c, .8, 1, .9);
        cairo_move_to(c, 390, y);
        cairo_show_text(c, t);
        y += 84;
      }
    });
  }

  void paintClock() {
    char t[32];
    time_t s = time(nullptr);
    strftime(t, sizeof t, "%H:%M\n%a %-d %b", localtime(&s));
    if (clockText == t) return;
    clockText = t;
    r.paint(clock, 256, 128, [&](cairo_t* c) {
      cairo_set_source_rgb(c, .05, .04, .035);
      cairo_paint(c);
      PangoLayout* l = pango_cairo_create_layout(c);
      auto nl = clockText.find('\n');
      pango_layout_set_markup(l, ("<span font='Sans Bold 42'>" + clockText.substr(0, nl) + "</span>\n<span font='Sans 16'>" + clockText.substr(nl + 1) + "</span>").c_str(), -1);
      pango_layout_set_width(l, 256 * PANGO_SCALE);
      pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
      cairo_set_source_rgb(c, 1, .86, .62);
      cairo_move_to(c, 0, 12);
      pango_cairo_show_layout(c, l);
      g_object_unref(l);
    });
  }

  // ---- drawing --------------------------------------------------------------------------
  void draw() {
    WindowId aw = shown();
    GLuint tv = aw ? wl.texture(aw) : 0;
    int tw = opt.tvW, th = opt.tvH;
    if (!tv) tv = idle.id, tw = idle.w, th = idle.h;

    if (modes.blend() == 2.f) {
      r.blitFit(tv, tw, th, w, h);  // the room is not drawn at all
    } else {
      float t = std::min(1.f, modes.blend());
      t = t * t * (3 - 2 * t);
      Camera c;
      c.pos = mix(body.pos, kTv + V3{0, 0, tvDistance()}, t);
      c.yaw = std::remainder(body.yaw, 6.2831853f) * (1 - t);
      c.pitch = body.pitch * (1 - t);
      r.begin(c, w, h, kFov, tv, kTv + V3{0, 0, .4f});
      drawRoom();
      r.quad(tv, kTv + V3{0, 0, .061f}, {kTvW / 2, 0, 0}, {0, kTvH / 2, 0});
    }
    hud();
    if (aw) wl.frameDone(aw, ms());
    wl.flush();
  }

  void drawRoom() {
    auto b = [&](float x, float y, float z, float sx, float sy, float sz, V3 c, Material m = kFlat) { r.box({x, y, z}, {sx, sy, sz}, c, m); };
    // Floor around the pit, two steps down into it
    b(-4.65f, -.25f, .1f, 3.7f, .5f, 8.2f, kOak, kWood);
    b(4.65f, -.25f, .1f, 3.7f, .5f, 8.2f, kOak, kWood);
    b(0, -.25f, -2.95f, 5.6f, .5f, 2.1f, kOak, kWood);
    b(0, -.25f, 3.15f, 5.6f, .5f, 2.1f, kOak, kWood);
    b(0, -.60f, .1f, 4.9f, .5f, 3.3f, kOak, kWood);
    b(0, -.34f, -1.725f, 5.6f, .32f, .35f, kDark, kWood);
    b(0, -.34f, 1.925f, 5.6f, .32f, .35f, kDark, kWood);
    b(-2.625f, -.34f, .1f, .35f, .32f, 4.0f, kDark, kWood);
    b(2.625f, -.34f, .1f, .35f, .32f, 4.0f, kDark, kWood);
    // Walls with the patio and entrance openings, ceiling
    auto wallZ = [&](float z, float x0, float x1) { b((x0 + x1) / 2, kCeil / 2, z, x1 - x0, kCeil, .2f, kWall); };
    wallZ(kZ0 - .1f, kX0, -5.3f), wallZ(kZ0 - .1f, -3.1f, kX1), wallZ(kZ1 + .1f, kX0, -4.7f), wallZ(kZ1 + .1f, -3.1f, kX1);
    b(-4.2f, 2.6f, kZ0 - .1f, 2.2f, .6f, .2f, kWall), b(-3.9f, 2.6f, kZ1 + .1f, 1.6f, .6f, .2f, kWall);
    b(kX0 - .1f, kCeil / 2, .1f, .2f, kCeil, 8.6f, kWall), b(kX1 + .1f, kCeil / 2, .1f, .2f, kCeil, 8.6f, kWall);
    b(0, kCeil + .05f, .1f, 13.4f, .1f, 8.6f, {.75f, .70f, .63f});
    for (float z : {-2.6f, .1f, 2.8f}) b(0, kCeil - .08f, z, 13, .16f, .18f, kDark, kWood);
    // Patio and porch
    b(-4.2f, -.08f, -5.75f, 4, .16f, 3.3f, {.62f, .48f, .38f}, kWood), b(-3.9f, -.08f, 5.4f, 3.4f, .16f, 2.2f, {.55f, .40f, .29f}, kWood);
    b(0, -.4f, -20, 60, .1f, 31, {.35f, .48f, .27f}), b(0, -.4f, 20, 60, .1f, 31, {.35f, .48f, .27f});
    for (float x : {-5.25f, -4.2f, -3.15f}) b(x, 1.15f, kZ0 - .1f, .07f, 2.3f, .08f, kBlack);
    b(-4.2f, 2.58f, kZ0 + .02f, .74f, .38f, .05f, kBlack);
    r.quad(clock.id, {-4.2f, 2.58f, kZ0 + .048f}, {.35f, 0, 0}, {0, .175f, 0});
    b(-4.78f, 1.1f, kZ1 + .75f, .06f, 2.2f, 1.3f, kOak, kWood);  // the front door, open
    plant(-5.8f, -6.6f), plant(-2.6f, -6.6f), plant(2.2f, -3.5f), plant(3.55f, 3.75f);
    b(-3.9f, .01f, 3.6f, 1.4f, .02f, .8f, {.60f, .44f, .27f});
    // TV wall
    b(0, kCeil / 2, kZ0 + .03f, 5.2f, kCeil, .06f, kDark, kWood);
    b(0, .25f, kZ0 + .3f, 3.2f, .46f, .42f, kOak, kWood);
    b(0, .54f, kZ0 + .32f, 1.3f, .09f, .12f, kBlack);
    for (float x : {-1.95f, 1.95f}) b(x, .5f, kZ0 + .3f, .26f, 1, .28f, kBlack);
    b(kTv.x, kTv.y, kTv.z, kTvW + .07f, kTvH + .07f, .12f, kBlack);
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
        else r.icon(x.tex, 96, p.empty() ? icons.find("application-x-executable") : p);
      }
      V3 c = trayPos(i);
      bool hot = modes.mode() == Mode::Walk && look.kind == Hit::Tray && look.i == i;
      r.box(c, {.14f, .14f, .03f}, hot ? kOak * 1.2f : kDark);
      glEnable(GL_BLEND);
      glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
      r.quad(x.tex.id, c + V3{0, 0, .017f}, {.055f, 0, 0}, {0, .055f, 0});
      glDisable(GL_BLEND);
    }
    if (trayTex.size() > tray.items().size() + 32) {
      for (auto& [k, x] : trayTex) glDeleteTextures(1, &x.tex.id);
      trayTex.clear();
    }
    // Sofa, rug, table
    b(0, -.345f, .1f, 3.9f, .02f, 2.9f, {.78f, .72f, .62f});
    b(0, -.1f, 1.35f, 3.8f, .42f, .8f, kSofa), b(0, .2f, 1.68f, 3.8f, .75f, .16f, kSofa);
    b(-1.6f, -.1f, .65f, .7f, .42f, 1.9f, kSofa), b(-1.9f, .2f, .65f, .14f, .7f, 1.9f, kSofa);
    b(-1.6f, .22f, 1.5f, .4f, .34f, .14f, {.38f, .48f, .33f}), b(1.5f, .22f, 1.5f, .4f, .34f, .14f, {.66f, .42f, .28f});
    b(0, .06f, -.1f, 1.8f, .06f, .85f, kOak, kWood);
    for (float x : {-.82f, .82f}) for (float z : {-.45f, .25f}) b(x, -.16f, z, .08f, .4f, .08f, kDark);
    drawTable();
    drawShelves();
    // Bazaar: counter, posts, canopy, sign, shopkeeper, crates
    b(4.85f, .5f, -1.75f, 2.7f, 1, .4f, kDark, kWood), b(3.7f, .5f, -2.8f, .4f, 1, 2.3f, kDark, kWood);
    b(4.85f, 1.03f, -1.75f, 2.8f, .06f, .5f, kOak, kWood);
    for (float x : {3.6f, 6.35f}) b(x, 1.3f, -1.65f, .14f, 2.6f, .14f, kDark, kWood);
    b(4.95f, 2.55f, -1.65f, 2.9f, .16f, .16f, kDark, kWood);
    for (float y : {1.3f, 1.9f}) b(5, y, kZ0 + .2f, 2.6f, .05f, .4f, kOak, kWood);
    for (int i = 0; i < 6; ++i) b(4.0f + float(i) * .42f, i % 2 ? 1.47f : 2.06f, kZ0 + .2f, .3f, .28f, .28f, {.72f, .55f, .36f});
    b(5.0f, .95f, -2.6f, .42f, .7f, .24f, {.42f, .29f, .20f}), b(5.0f, 1.43f, -2.6f, .23f, .27f, .23f, {.88f, .68f, .55f}), b(5.0f, 1.59f, -2.62f, .25f, .09f, .25f, {.30f, .19f, .12f});
    b(4.65f, 2.15f, -1.6f, .04f, .04f, .04f, {1, .85f, .6f}, kGlow);
    sign("BAZAAR", {4.95f, 2.28f, -1.54f}, {1, 0, 0}, .13f, {.16f, .10f, .07f});
    // Workbench
    b(5.95f, .74f, 2.1f, .95f, .05f, 3.8f, {.62f, .63f, .65f}), b(4.7f, .74f, 3.75f, 1.6f, .05f, .8f, {.62f, .63f, .65f});
    b(4.1f, .37f, 3.75f, .05f, .7f, .7f, kBlack), b(5.95f, .37f, .25f, .8f, .7f, .05f, kBlack);
    for (int i = 0; i < 3; ++i) {
      float z = .85f + float(i) * 1.05f;
      b(6.2f, 1.2f, z, .05f, .56f, .96f, kBlack), b(6.25f, .85f, z, .1f, .2f, .1f, kBlack);
      r.quad(panel.id, {6.17f, 1.2f, z}, {0, 0, .46f}, {0, .26f, 0});
      b(5.75f, .78f, z, .16f, .02f, .45f, kBlack);
    }
    b(kX1 - .03f, 2.1f, 2.1f, .05f, .9f, 1.6f, kBlack);
    r.quad(panel.id, {kX1 - .06f, 2.1f, 2.1f}, {0, 0, .77f}, {0, .43f, 0});
    b(4.3f, 1.0f, 3.8f, .24f, .48f, .5f, kBlack), b(4.3f, 1.0f, 3.54f, .18f, .4f, .02f, kGreen * .7f, kGlow);
  }
  void plant(float x, float z) {
    r.box({x, .2f, z}, {.36f, .4f, .36f}, {.78f, .76f, .72f});
    for (int i = 0; i < 5; ++i) {
      float a = float(i) * 1.26f, l = .62f + .12f * float(i);
      r.box({x + std::cos(a) * .15f, l, z + std::sin(a) * .15f}, {.17f, .5f, .17f}, {.22f, .42f + .03f * float(i), .20f});
    }
  }
  void sign(const std::string& s, V3 c, V3 right, float hh, V3 back) {
    auto t = r.text(s, 64);
    float hw = hh * float(t.w) / float(t.h);
    V3 n{right.z ? 1.f : 0.f, 0, right.x ? 1.f : 0.f};
    r.box(c - n * .02f, V3{std::fabs(right.x) * (hw + .05f) * 2 + n.x * .03f, hh * 2, std::fabs(right.z) * (hw + .05f) * 2 + n.z * .03f}, back, kGlow);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    r.quad(t.id, c, right * hw, {0, hh, 0});
    glDisable(GL_BLEND);
  }
  void drawShelves() {
    static const V3 tint[kShelves] = {{.80f, .42f, .10f}, {.13f, .38f, .75f}, {.75f, .16f, .16f}, {.42f, .22f, .70f}, {.10f, .55f, .28f}, {.62f, .20f, .58f}};
    float len = kBayW * float(int(kShelves)), mid = kShelfZ + len / 2;
    r.box({kX0 + .03f, 1.35f, mid}, {.06f, 2.7f, len}, kDark, kWood);
    for (int i = 0; i <= kShelves; ++i) r.box({kX0 + .18f, 1.35f, kShelfZ + float(i) * kBayW}, {.36f, 2.7f, .05f}, kOak, kWood);
    for (int i = 0; i <= kRows; ++i) r.box({kX0 + .18f, .55f + float(i) * .33f, mid}, {.34f, .03f, len}, kOak, kWood);
    r.box({kX0 + .18f, .27f, mid}, {.34f, .52f, len}, kDark, kWood);
    for (int b = 0; b < kShelves; ++b) {
      std::string name = kShelfNames[b];
      int pages = (int(bays[b].size()) + kPerPage - 1) / kPerPage;
      if (pages > 1) name += "  " + std::to_string(page[b] + 1) + "/" + std::to_string(pages);
      sign(name, {kShelfX + .02f, 2.43f, kShelfZ + kBayW * (float(b) + .5f)}, {0, 0, -1}, .085f, tint[b]);
      for (int n = 0; n < kPerPage && page[b] * kPerPage + n < int(bays[b].size()); ++n) {
        int i = bays[b][page[b] * kPerPage + n];
        V3 p = casePos(b, n), c = hashColor(apps[i].name);
        p.y -= .01f;
        bool hot = modes.mode() == Mode::Walk && look.kind == Hit::Case && look.i == i;
        if (hot) p.x += .07f;
        r.box(p, {.03f, .21f, .15f}, c * .6f);
        r.quad(r.caseCover(apps[i].name, c, "", iconOf[size_t(i)]).id, p + V3{.016f, 0, 0}, {0, 0, -.073f}, {0, .103f, 0}, hot ? 1.15f : .85f);
      }
    }
  }
  void drawTable() {
    for (int i = 0; i < SlotTable::kSlots; ++i) {
      V3 p = slotPos(i);
      bool on = table.active == i;
      auto& s = table.slots[i];
      r.box({p.x, .093f, p.z}, {.27f, .008f, .36f}, on ? kGreen : V3{.12f, .38f, .22f}, kGlow);
      r.box({p.x, .097f, p.z}, {.25f, .008f, .34f}, {.13f, .10f, .08f});
      if (s) {  // an open case: cover and disc tray
        r.box({p.x, .112f, p.z}, {.23f, .022f, .31f}, hashColor(s->name) * .6f);
        r.quad(r.caseCover(s->name, hashColor(s->name), std::to_string(i + 1), s->icon).id, {p.x, .124f, p.z}, {.112f, 0, 0}, {0, 0, -.152f}, s->window ? 1 : .45f);
      } else {
        auto t = r.text(std::to_string(i + 1), 64);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        r.quad(t.id, {p.x, .103f, p.z}, {.08f * float(t.w) / float(t.h), 0, 0}, {0, 0, -.08f});
        glDisable(GL_BLEND);
      }
    }
    for (size_t i = 0; i < std::min<size_t>(table.waiting.size(), 8); ++i)  // the waiting pile
      r.box({.2f, .1f + float(i) * .022f, -.4f}, {.31f, .02f, .2f}, hashColor(table.waiting[i].name));
  }

  std::string prompt() const {
    if (modes.mode() != Mode::Walk || search.open) return "";
    if (!captured) return "Click to look around, or use the arrow keys";
    switch (look.kind) {
      case Hit::Tv: return "[E] Use TV    [F] Fullscreen    Scroll: volume";
      case Hit::Case: return "[E] Start " + apps[look.i].name;
      case Hit::Bay: return bays[look.i].size() > kPerPage ? "Scroll for more" : "";
      case Hit::Slot: return "[E] Show " + table.slots[look.i]->name + "    [X] Close";
      case Hit::Bazaar: return "[E] Browse packages";
      case Hit::Bench: return "[E] Workbench";
      case Hit::Tray: return look.i < int(tray.items().size()) ? "[E] " + tray.items()[size_t(look.i)].name() + "    [X] Menu" : "";
      case Hit::Door: return session ? "[E] Lock, log out or shut down" : "[E] Leave";
      default: return "";
    }
  }
  void hud() {
    r.overlay(w, h);
    float s = std::max(1.f, float(h) / 900);
    auto line = [&](const std::string& t, float y) {
      auto x = r.text(t, int(20 * s), true);
      r.sprite(x.id, (float(w) - float(x.w)) / 2, y, float(x.w), float(x.h));
    };
    if (modes.blend() == 0.f) {
      auto d = r.text("•", int(18 * s));
      r.sprite(d.id, float(w - d.w) / 2, float(h - d.h) / 2, float(d.w), float(d.h), .8f);
    }
    if (auto p = prompt(); !p.empty() && menu.items.empty()) line(p, float(h) * .86f);
    if (modes.mode() == Mode::Focus && modes.blend() <= 1.f)
      line(opt.bareF ? "Ctrl+Esc leave    F fullscreen    Ctrl+1-5 switch" : "Ctrl+Esc leave    Super+F fullscreen    Ctrl+1-5 switch    Super search", float(h) - 40 * s);
    std::erase_if(toasts, [](auto& t) { return now() >= t.until; });
    float y = 24 * s;
    for (auto& t : toasts)
      if (t.always || modes.blend() < 2.f) line(t.text, y), y += 44 * s;
    if (search.open) {
      float top = float(h) * .24f;
      line(search.query.empty() ? "Type to find an app" : search.query + "|", top);
      for (size_t i = 0; i < search.found.size(); ++i)
        line((int(i) == search.sel ? "▸  " : "") + search.found[i].label + (int(i) == search.sel ? "  ◂" : ""), top + float(i + 1) * 44 * s + 12 * s);
    }
    if (!menu.items.empty()) {
      float top = float(h) * .5f - float(menu.items.size() + 1) * 22 * s;
      line(menu.title, top - 16 * s);
      for (size_t i = 0; i < menu.items.size(); ++i)
        line((int(i) == menu.sel ? "▸  " : "") + menu.items[i].label + (int(i) == menu.sel ? "  ◂" : ""), top + float(i + 1) * 44 * s);
    }
    glDisable(GL_BLEND);
  }

  void shutdown() {
    if (!gl) { SDL_Quit(); return; }
    modes.leave();
    for (int i = 0; i < SlotTable::kSlots; ++i) closeSlot(i);
    table.waiting.clear();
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
    std::ostringstream o;
    o << "mode=" << m[int(modes.mode())] << " active=" << table.active + 1 << " slots=" << used << " windows=" << wins << " waiting=" << table.waiting.size()
      << " dmabuf=" << i.dmabuf << " x11=" << i.x11 << " locked=" << wl.pointerLocked() << " title=" << i.title;
    return o.str();
  }
  void runScript() {
    while (!script.empty() && now() >= resumeAt && !quit) {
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
        body.pos.y = 1.65f + floorAt(body.pos.x, body.pos.z);
        look = pick(body.pos, body.forward());
      } else if (cmd == "yaw") {  // passes when we look in a direction between the two
        float lo, hi;
        arg >> lo >> hi;
        if (body.yaw < lo || body.yaw > hi) fail("yaw is " + std::to_string(body.yaw) + ", not " + rest);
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
        pointer(x * float(w), y * float(h));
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
    else if (a == "--tv" && more) ok = size(argv[++i], &o.tvW, &o.tvH);
    else if (a == "--window" && more) ok = size(argv[++i], &o.w, &o.h);
    else if (a == "--script" && more) o.script = argv[++i];
    else ok = false;
    if (!ok) {
      std::fprintf(stderr, "usage: cabin [--fullscreen] [--tv WxH] [--window WxH] [--bare-f] [--script FILE]\n");
      return 2;
    }
  }
  return std::make_unique<Cabin>()->run(o);
}
