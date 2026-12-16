#include "workbench.h"

#include <pango/pangocairo.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

namespace cabin {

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

// ---- the workbench ----------------------------------------------------------------

void Workbench::watch(dev_t gpu) {
  std::error_code ec;
  std::string p = "/sys/dev/char/" + std::to_string(major(gpu)) + ":" + std::to_string(minor(gpu)) + "/device/gpu_busy_percent";
  if (gpu && std::filesystem::exists(p, ec)) { gpuPath_ = p; return; }
  for (auto& e : std::filesystem::directory_iterator("/sys/class/drm", ec))
    if (auto q = e.path() / "device/gpu_busy_percent"; std::filesystem::exists(q, ec)) { gpuPath_ = q; return; }
}
void Workbench::sample() {
  std::ifstream st("/proc/stat");
  std::string cpuTag;
  unsigned long long v[8] = {}, total = 0;
  st >> cpuTag;
  for (auto& x : v) { st >> x; total += x; }
  unsigned long long idle = v[3] + v[4];
  if (total > total0_ && total0_) cpu_ = 1.f - float(idle - idle0_) / float(total - total0_);
  idle0_ = idle, total0_ = total;
  std::ifstream mi("/proc/meminfo");
  double all = 1, avail = 1;
  for (std::string k, unit; mi >> k;) {
    double n;
    mi >> n;
    std::getline(mi, unit);
    if (k == "MemTotal:") all = n;
    if (k == "MemAvailable:") { avail = n; break; }
  }
  ram_ = float(1 - avail / all);
  if (int g; !gpuPath_.empty() && std::ifstream(gpuPath_) >> g) gpu_ = float(g) / 100;
  history_.push_back({cpu_, ram_, gpu_});
  if (history_.size() > 90) history_.pop_front();
  stale_ = true;
}
void Workbench::paint(Renderer& r) {
  if (!std::exchange(stale_, false)) return;
  static constexpr double hue[3][3] = {{.25, 1, .55}, {.35, .80, 1}, {1, .72, .30}};
  static const char* name[3] = {"CPU", "RAM", "GPU"};
  auto back = [](cairo_t* c) { cairo_set_source_rgb(c, .015, .045, .04), cairo_paint(c); };
  r.paint(gauges, 512, 298, [&](cairo_t* c) {
    back(c);
    cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
    for (int i = 0; i < 3; ++i) {
      double x = 92 + i * 164, y = 140, v = std::array{cpu_, ram_, gpu_}[size_t(i)], a0 = .75 * M_PI;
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
      size_t n = history_.size();
      if (n < 2 || history_.back()[size_t(i)] < 0) continue;
      cairo_new_path(c);
      for (size_t k = 0; k < n; ++k) cairo_line_to(c, 620 - double(n - 1 - k) * 600 / 89, 350 - 280 * std::clamp(history_[k][size_t(i)], 0.f, 1.f));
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
  int mins = int(up / 60);
  std::string rows[4][2] = {{"Name", u.nodename}, {"Kernel", u.release}, {"Up for", (mins >= 60 ? std::to_string(mins / 60) + " h " : "") + std::to_string(mins % 60) + " min"},
                            {"Disk free", ec ? "n/a" : std::to_string(disk.available >> 30) + " of " + std::to_string(disk.capacity >> 30) + " GB"}};
  r.paint(facts, 512, 298, [&](cairo_t* c) {
    back(c);
    for (int i = 0; i < 4; ++i) {
      cairo_set_source_rgb(c, .35, .85, .60), words(c, rows[i][0], "Sans 15", 30, 52 + i * 64);
      cairo_set_source_rgb(c, .88, 1, .95), words(c, rows[i][1], "Sans Bold 16", 190, 52 + i * 64);
    }
  });
}

// ---- the time --------------------------------------------------------------------

static void paintHills(cairo_t* c) {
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
}

WallClock::~WallClock() { if (hills_) cairo_surface_destroy(hills_); }
void WallClock::tick() {
  char t[64];
  time_t s = time(nullptr);
  tm at{};
  strftime(t, sizeof t, "%H:%M\n%a %-d %b\n%A, %-d %B", localtime_r(&s, &at));
  if (now_ == t) return;
  now_ = t;
  std::istringstream in(now_);
  std::getline(in, time_), std::getline(in, day_), std::getline(in, longDay_);
}
void WallClock::paint(Renderer& r) {
  if (onWall_ == now_) return;
  onWall_ = now_;
  r.paint(wall, 352, 176, [&](cairo_t* c) {
    cairo_set_source_rgb(c, .035, .03, .028), cairo_paint(c);
    cairo_set_source_rgb(c, 1, .83, .56);
    words(c, time_, "Sans Bold 56", 176, 72, 1), words(c, day_, "Sans Medium 21", 176, 142, 1);
  });
}
Tex WallClock::picture(Renderer& r) {
  if (onTv_ == now_) return tv_;
  onTv_ = now_;
  if (!hills_) {
    hills_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1920, 1080);
    cairo_t* c = cairo_create(hills_);
    paintHills(c), cairo_destroy(c);
  }
  r.paint(tv_, 1920, 1080, [&](cairo_t* c) {
    cairo_set_source_surface(c, hills_, 0, 0), cairo_paint(c);
    cairo_set_source_rgb(c, .93, 1, .98);
    words(c, time_, "Sans Light 118", 960, 400, 1), words(c, longDay_, "Sans 30", 960, 535, 1);
    cairo_set_source_rgba(c, .85, 1, .95, .72), words(c, "Pick a case from the shelf, or tap Super to search", "Sans 21", 960, 985, 1);
  });
  return tv_;
}

}  // namespace cabin
