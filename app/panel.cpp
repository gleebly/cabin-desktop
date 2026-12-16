#include "panel.h"

#include <fcntl.h>
#include <pango/pangocairo.h>
#include <spawn.h>
#include <string.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>

extern char** environ;

namespace cabin {

std::vector<std::string> split(const std::string& s, char by) {
  std::vector<std::string> v;
  size_t a = 0;
  for (size_t b; (b = s.find(by, a)) != std::string::npos; a = b + 1) v.push_back(s.substr(a, b - a));
  v.push_back(s.substr(a));
  return v;
}
void chop(std::string& s) {  // the last character, however many bytes
  while (!s.empty() && (s.back() & 0xC0) == 0x80) s.pop_back();
  if (!s.empty()) s.pop_back();
}
void wipe(std::string& s) {
  explicit_bzero(s.data(), s.size());
  s.clear();
}

void ink(cairo_t* c, double a) { cairo_set_source_rgba(c, 1, .97, .92, a); }
void amber(cairo_t* c, double a) { cairo_set_source_rgba(c, .98, .70, .36, a); }

double put(cairo_t* c, const std::string& t, double px, bool bold, double x, double y, double wide, int lines, int align) {
  PangoLayout* l = layoutFor(c, t, int(std::lround(px)), bold);
  pango_layout_set_width(l, int(wide * PANGO_SCALE)), pango_layout_set_height(l, -lines), pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  if (align) pango_layout_set_alignment(l, align == 1 ? PANGO_ALIGN_CENTER : PANGO_ALIGN_RIGHT);
  int h;
  pango_layout_get_pixel_size(l, nullptr, &h);
  cairo_move_to(c, x, y);
  pango_cairo_show_layout(c, l);
  g_object_unref(l);
  return h;
}
void spinner(cairo_t* c, double x, double y, int step) {
  for (int k = 0; k < 8; ++k) {
    double a = k * M_PI / 4;
    amber(c, .12 + .88 * (((k - step) % 8 + 8) % 8) / 7.0);
    cairo_new_path(c), cairo_arc(c, x + std::cos(a) * 9, y + std::sin(a) * 9, 2, 0, 2 * M_PI), cairo_fill(c);
  }
}

void panelButton(cairo_t* c, double x, double y, double w, const std::string& label, const std::string& key, int look, bool hot) {
  rounded(c, x, y, w, 46, 13);
  if (look == 1) cairo_set_source_rgba(c, .96, .62, .26, hot ? 1 : .90);
  else if (look == 2) cairo_set_source_rgba(c, .82, .30, .24, hot ? 1 : .85);
  else cairo_set_source_rgba(c, 1, .92, .80, hot ? .20 : .10);
  cairo_fill(c);
  if (look == 1) cairo_set_source_rgb(c, .15, .09, .04);
  else ink(c);
  put(c, label, 17, true, x + 8, y + 11, w - 16, 1, 1);
  if (!key.empty()) {
    if (look == 1) cairo_set_source_rgba(c, .15, .09, .04, .6);
    else ink(c, .5);
    put(c, key, 12, false, x + 8, y + 15, w - 22, 1, 2);
  }
}

void ask(Query& q, const std::vector<std::string>& args) {
  drop(q);
  int p[2];
  if (pipe2(p, O_CLOEXEC)) return;
  auto a = args;
  std::vector<char*> ap;
  for (auto& s : a) ap.push_back(s.data());
  ap.push_back(nullptr);
  posix_spawn_file_actions_t fa;
  posix_spawnattr_t at;
  posix_spawn_file_actions_init(&fa), posix_spawnattr_init(&at);
  posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&fa, p[1], 1);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  sigset_t def;
  sigemptyset(&def), sigaddset(&def, SIGPIPE);
  posix_spawnattr_setsigdefault(&at, &def);
  posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF);
  if (posix_spawn(&q.pid, ap[0], &fa, &at, ap.data(), environ)) q.pid = 0;
  posix_spawn_file_actions_destroy(&fa), posix_spawnattr_destroy(&at);
  ::close(p[1]);
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  q.fd = p[0];
}
void drop(Query& q) {
  if (q.pid > 0) kill(-q.pid, SIGTERM);
  if (q.fd >= 0) ::close(q.fd);
  q = {};
}
bool read(Query& q) {
  if (q.fd < 0) return false;
  char b[8192];
  for (;;) {
    ssize_t n = ::read(q.fd, b, sizeof b);
    if (n > 0) { q.out.append(b, size_t(n)); continue; }
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return false;
    ::close(q.fd);
    q.fd = -1, q.pid = 0;
    return true;
  }
}

}  // namespace cabin
