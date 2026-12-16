#include "bazaar.h"

#include <fcntl.h>
#include <pango/pangocairo.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <utility>

extern char** environ;

namespace cabin {
namespace {

constexpr double kW = 1120, kH = 700, kSide = 712, kRowH = 60, kListY = 162;
constexpr int kShown = 8;
const std::string kAsk = "\x02password\x02";  // what sudo prints when it wants the password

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
void ink(cairo_t* c, double a = 1) { cairo_set_source_rgba(c, 1, .97, .92, a); }
void amber(cairo_t* c, double a = 1) { cairo_set_source_rgba(c, .98, .70, .36, a); }

// Draws text with its top at y and returns its height. lines > 1 wraps.
double put(cairo_t* c, const std::string& t, double px, bool bold, double x, double y, double wide, int lines = 1, int align = 0) {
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

}  // namespace

// ---- asking the script ----------------------------------------------------------

void Bazaar::ask(Query& q, const std::vector<std::string>& args) {
  drop(q);
  int p[2];
  if (pipe2(p, O_CLOEXEC)) return;
  std::vector<std::string> a{script};
  a.insert(a.end(), args.begin(), args.end());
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
void Bazaar::drop(Query& q) {
  if (q.pid > 0) kill(-q.pid, SIGTERM);
  if (q.fd >= 0) ::close(q.fd);
  q = {};
}
bool Bazaar::read(Query& q) {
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

void Bazaar::exited(pid_t pid, int status) {
  if (pid == list_.pid) list_.pid = 0;  // nothing left to stop; the answer may still be in the pipe
  if (pid == detail_.pid) detail_.pid = 0;
  if (pid != job_.pid || pid <= 0) return;
  jobOutput();
  if (!job_.line.empty()) jobLine(std::exchange(job_.line, ""));
  ::close(job_.fd);
  job_.fd = -1, job_.pid = 0, job_.asking = false;
  wipe(password_);
  job_.ok = WIFEXITED(status) && !WEXITSTATUS(status);
  infos_.clear(), infoFor_.clear();
  infoAt_ = now_;
  std::string n = job_.title;
  if (job_.ok) job_.stage = job_.what == Do::Install ? n + " is on your shelf" : job_.what == Do::Remove ? n + " is gone" : "Everything is up to date";
  else if (job_.cancelled) job_.stage = "Cancelled, nothing was changed";
  else {
    job_.stage = "That didn't go through";
    if (job_.trouble.empty() && job_.asked > 1) job_.trouble = "The password was not accepted.";
    if (job_.trouble.find("retriev") != std::string::npos || job_.trouble.find("404") != std::string::npos)
      job_.trouble = "The shop's list is older than the store's. Update everything first, then try again.";
  }
  if (!open_ && say) say("Bazaar: " + job_.stage);
  step_ = Step::Done;
  listAt_ = now_;  // refresh what is installed
  dirty_ = true;
}

// ---- changing the system ---------------------------------------------------------

void Bazaar::run() {
  if (busy()) return;
  const Row* r = row();
  if (!r && plan_ != Do::Update) return;
  job_ = {};
  job_.what = plan_;
  if (r) job_.row = *r;
  job_.title = plan_ == Do::Update ? "Update" : nameOf(*r);
  job_.stage = "Just a moment";
  std::vector<std::string> a{script};
  if (plan_ == Do::Update) a.push_back("update");
  else a.insert(a.end(), {plan_ == Do::Install ? "install" : "remove", r->source, r->name});
  std::vector<std::string> env;
  for (char** e = environ; *e; ++e)
    if (strncmp(*e, "SUDO_", 5)) env.push_back(*e);
  env.push_back("SUDO_PROMPT=" + kAsk);
  std::vector<char*> ap, ep;
  for (auto& s : a) ap.push_back(s.data());
  for (auto& s : env) ep.push_back(s.data());
  ap.push_back(nullptr), ep.push_back(nullptr);
  // Spawned, not forked: a forked child leaves the GPU only once its queue is empty, which
  // may never be while we go on drawing. Spawning holds us still until it has left.
  winsize ws{24, 110, 0, 0};
  int fd = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC), err = 0;
  char tty[64];
  if (fd < 0 || grantpt(fd) || unlockpt(fd) || (err = ptsname_r(fd, tty, sizeof tty))) err = err ? err : errno;
  pid_t pid = 0;
  if (!err) {
    ioctl(fd, TIOCSWINSZ, &ws);
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    posix_spawn_file_actions_init(&fa), posix_spawnattr_init(&at);
    posix_spawn_file_actions_addopen(&fa, 0, tty, O_RDWR, 0);  // first terminal of a new session: its controlling one
    posix_spawn_file_actions_adddup2(&fa, 0, 1), posix_spawn_file_actions_adddup2(&fa, 0, 2);
    sigset_t def;
    sigemptyset(&def);
    for (int s : {SIGINT, SIGTERM, SIGPIPE, SIGCHLD, SIGHUP}) sigaddset(&def, s);
    posix_spawnattr_setsigdefault(&at, &def);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGDEF);
    err = posix_spawn(&pid, ap[0], &fa, &at, ap.data(), ep.data());
    posix_spawn_file_actions_destroy(&fa), posix_spawnattr_destroy(&at);
  }
  if (err) {
    if (fd >= 0) ::close(fd);
    job_.stage = "Could not start", job_.trouble = strerror(err), step_ = Step::Done;
    return;
  }
  fcntl(fd, F_SETFL, O_NONBLOCK);
  job_.pid = pid, job_.fd = fd;
  step_ = Step::Browse;
  dirty_ = true;
}

void Bazaar::jobOutput() {
  if (job_.fd < 0) return;
  char b[8192];
  for (ssize_t n; (n = ::read(job_.fd, b, sizeof b)) > 0;) job_.raw.append(b, size_t(n));
  if (job_.raw.empty()) return;
  std::string in = std::move(job_.raw);
  job_.raw.clear();
  for (size_t i = 0; i < in.size(); ++i) {
    char ch = in[i];
    if (ch == 2) {
      if (in.compare(i, kAsk.size(), kAsk) == 0) {
        i += kAsk.size() - 1;
        job_.asking = true, ++job_.asked;
        job_.trouble.clear();
        wipe(password_);
        if (!open_ && say) say("The Bazaar needs your password: press E there");
      } else if (in.size() - i < kAsk.size()) {  // the rest is still on its way
        job_.raw = in.substr(i);
        break;
      }
    } else if (ch == 27) {  // colours and cursor movement
      size_t e = i + 1;
      if (e < in.size() && in[e] == '[') for (++e; e < in.size() && !(in[e] >= '@' && in[e] <= '~');) ++e;
      if (e >= in.size()) { job_.raw = in.substr(i); break; }
      i = e;
    } else if (ch == '\r' || ch == '\n') {
      if (!job_.line.empty()) jobLine(std::exchange(job_.line, ""));
    } else if (static_cast<unsigned char>(ch) >= 32) {
      job_.line += ch;
    }
  }
  dirty_ = true;
}

void Bazaar::jobLine(std::string s) {
  auto a = s.find_first_not_of(' ');
  if (a == std::string::npos) return;
  s = s.substr(a, s.find_last_not_of(' ') - a + 1);
  bool bar = s.back() == '%' && s.find('[') != std::string::npos;
  if (bar) {
    auto p = s.find_last_of(" ]");
    job_.part = std::clamp(float(atof(s.c_str() + (p == std::string::npos ? 0 : p + 1))) / 100, 0.f, 1.f);
    s = s.substr(0, s.rfind('['));
    while (!s.empty() && s.back() == ' ') s.pop_back();
  }
  int i = 0, n = 0;
  char verb[24] = "";
  std::string what = s;
  if (std::sscanf(s.c_str(), "(%d/%d) %23s", &i, &n, verb) == 3) {
    auto sp = s.find(") ");
    what = s.substr(sp + 2);
    what[0] = char(std::toupper(what[0]));
    if (n > 0) job_.part = (float(i - 1) + (bar ? std::max(0.f, job_.part) : 1)) / float(n);
    job_.stage = what;
  } else if (bar) {
    job_.stage = s.find("/s") != std::string::npos ? "Downloading" : job_.stage;
    if (s.starts_with("Total") || s.find("/s") != std::string::npos) return;  // the bar says it all
  } else if (s.starts_with(":: ") || s.starts_with("==> ")) {
    job_.stage = s.substr(s.find(' ') + 1), job_.part = -1;
  }
  while (!job_.stage.empty() && job_.stage.back() == '.') job_.stage.pop_back();
  if (s.starts_with("error:")) job_.trouble = s.substr(7);
  if (bar && !job_.log.empty() && job_.log.back() == s) return;
  job_.log.push_back(s);
  if (job_.log.size() > 60) job_.log.pop_front();
}

void Bazaar::submit() {
  if (!job_.asking) return;
  password_ += '\n';
  for (size_t at = 0; at < password_.size();) {
    ssize_t n = write(job_.fd, password_.data() + at, password_.size() - at);
    if (n <= 0) break;
    at += size_t(n);
  }
  wipe(password_);
  job_.asking = false;
  dirty_ = true;
}

// ---- browsing -------------------------------------------------------------------

void Bazaar::open(const std::string& query) {
  open_ = true, openedAt_ = now_;
  if (!busy()) step_ = Step::Browse, job_ = {};
  hover_ = -1, mx_ = my_ = -1;
  query_ = query;
  show(query.empty() ? View::Popular : View::Search);
}
void Bazaar::close() {
  open_ = false;
  wipe(password_);
  drop(list_), drop(detail_);
  loading_ = false;
}

void Bazaar::show(View v) {
  view_ = v;
  if (v != View::Search) query_.clear();
  if (step_ != Step::Browse && !busy()) step_ = Step::Browse;
  rows_.clear(), sel_ = top_ = 0, hover_ = -1;
  infoFor_.clear();
  listAt_ = now_, loading_ = true;
  dirty_ = true;
}
void Bazaar::edited() {
  if (query_.empty()) { show(View::Popular); return; }
  view_ = View::Search;
  if (!busy()) step_ = Step::Browse;
  listAt_ = now_ + .18, loading_ = true;  // wait for a pause in typing
  dirty_ = true;
}

const Bazaar::Info* Bazaar::info() const {
  const Row* r = row();
  if (!r) return nullptr;
  auto it = infos_.find(id(*r));
  return it == infos_.end() ? nullptr : &it->second;
}

void Bazaar::choose(int i) {
  if (rows_.empty()) { sel_ = 0; return; }
  sel_ = std::clamp(i, 0, int(rows_.size()) - 1);
  top_ = std::clamp(top_, std::max(0, sel_ - kShown + 1), sel_);
  if (!busy()) step_ = Step::Browse;
  infoAt_ = now_ + .10;
  dirty_ = true;
}

void Bazaar::propose(Do what) {
  if (busy() || (what != Do::Update && !info())) return;
  plan_ = what, step_ = Step::Confirm;
  dirty_ = true;
}

void Bazaar::primary() {
  if (busy()) return;
  if (step_ == Step::Confirm) { run(); return; }
  if (step_ == Step::Done) {
    if (!job_.ok || job_.what != Do::Install) { step_ = Step::Browse, dirty_ = true; return; }
  } else if (view_ == View::Updates) {
    if (!rows_.empty()) propose(Do::Update);
    return;
  }
  const Info* i = info();
  if (!i) return;
  if (!i->installed) { propose(Do::Install); return; }
  if (i->app.empty()) return;
  std::string app = i->app;
  close();
  if (start) start(app);
}

void Bazaar::key(SDL_Scancode sc, const std::string& text) {
  dirty_ = true;
  if (busy() && job_.asking) {
    if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) submit();
    else if (sc == SDL_SCANCODE_BACKSPACE) chop(password_);
    else if (sc == SDL_SCANCODE_ESCAPE) {  // Ctrl+C at the question
      job_.cancelled = true, job_.asking = false;
      wipe(password_);
      if (write(job_.fd, "\x03", 1) != 1) kill(-job_.pid, SIGINT);
    } else if (password_.size() < 250) {
      password_.reserve(256);  // never moved, so wiping it leaves no copies
      password_ += text;
    }
    return;
  }
  if (sc == SDL_SCANCODE_ESCAPE) {
    if (step_ == Step::Confirm) step_ = Step::Browse;
    else close();
  } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) primary();
  else if (sc == SDL_SCANCODE_DOWN) choose(sel_ + 1);
  else if (sc == SDL_SCANCODE_UP) choose(sel_ - 1);
  else if (sc == SDL_SCANCODE_PAGEDOWN) choose(sel_ + kShown);
  else if (sc == SDL_SCANCODE_PAGEUP) choose(sel_ - kShown);
  else if (sc == SDL_SCANCODE_TAB) show(view_ == View::Popular ? View::Installed : view_ == View::Installed ? View::Updates : View::Popular);
  else if (sc == SDL_SCANCODE_DELETE) { if (info() && info()->installed && view_ != View::Updates) propose(Do::Remove); }
  else if (sc == SDL_SCANCODE_BACKSPACE) { if (!query_.empty()) chop(query_), edited(); }
  else if (!text.empty() && query_.size() < 60 && !(text == " " && query_.empty())) query_ += text, edited();
}

void Bazaar::point(float x, float y) {
  mx_ = (x - ox_) / s_, my_ = (y - oy_) / s_;
  int h = -1;
  for (size_t i = 0; i < spots_.size(); ++i)
    if (auto& p = spots_[i]; mx_ >= p.x && my_ >= p.y && mx_ < p.x + p.w && my_ < p.y + p.h) h = int(i);
  if (h != hover_) hover_ = h, dirty_ = true;
}
void Bazaar::click() {
  if (hover_ >= 0 && hover_ < int(spots_.size())) {
    auto act = spots_[size_t(hover_)].act;  // may rebuild the list it lives in
    act();
    dirty_ = true;
  } else if (mx_ < 0 || my_ < 0 || mx_ > kW || my_ > kH) {
    close();
  }
}
void Bazaar::wheel(int dy) {
  top_ = std::clamp(top_ + dy * 2, 0, std::max(0, int(rows_.size()) - kShown));
  hover_ = -1, dirty_ = true;
}

void Bazaar::poll(double now) {
  now_ = now;
  jobOutput();
  if (!open_) return;
  if (listAt_ && now >= listAt_) {
    listAt_ = 0;
    const char* verb[] = {"popular", "installed", "updates", "search"};
    std::vector<std::string> a{verb[int(view_)]};
    if (view_ == View::Search) a.push_back(query_);
    ask(list_, a);
  }
  if (read(list_)) {
    std::string was = row() ? id(*row()) : "";
    rows_.clear();
    for (auto& l : split(list_.out, '\n')) {
      auto f = split(l, '\t');
      if (f.size() >= 6) rows_.push_back({f[0], f[1], f[2], f[4], f[5], f[3] == "1"});
    }
    loading_ = false;
    int at = 0;
    for (size_t i = 0; i < rows_.size(); ++i) if (id(rows_[i]) == was) at = int(i);
    Step keep = step_;
    choose(at);
    step_ = keep;
    infoAt_ = now;
  }
  if (infoAt_ && now >= infoAt_) {
    infoAt_ = 0;
    if (const Row* r = row(); r && !infos_.count(id(*r))) infoFor_ = id(*r), ask(detail_, {"info", r->source, r->name});
  }
  if (read(detail_)) {
    Info i;
    for (auto& l : split(detail_.out, '\n')) {
      auto t = l.find('\t');
      if (t == std::string::npos) continue;
      std::string k = l.substr(0, t), v = l.substr(t + 1);
      if (k == "version") i.version = v;
      else if (k == "about") i.about = v;
      else if (k == "url") i.url = v;
      else if (k == "licence") i.licence = v;
      else if (k == "download") i.download = v;
      else if (k == "size") i.size = v;
      else if (k == "also") i.also = v;
      else if (k == "app") i.app = v;
      else if (k == "installed") i.installed = true;
    }
    if (!infoFor_.empty()) infos_[infoFor_] = i;
    dirty_ = true;
  }
  if ((loading_ || busy()) && now > spinAt_) spinAt_ = now + .08, ++spin_, dirty_ = true;
}

std::string Bazaar::state() const {
  std::string step = busy() ? job_.asking ? "password" : "working" : step_ == Step::Confirm ? "confirm" : step_ == Step::Done ? job_.ok ? "done" : "failed" : loading_ ? "loading" : info() ? "ready" : "browsing";
  return !open_ ? "closed" : step;
}

// ---- drawing --------------------------------------------------------------------

std::string Bazaar::greeting() const {
  if (busy()) return job_.asking ? "\"I'll need your signature for this.\"" : "\"Right away. You can leave me to it.\"";
  if (step_ == Step::Done) return job_.ok ? "\"Pleasure doing business.\"" : job_.cancelled ? "\"No trouble at all.\"" : "\"Hm. That didn't work.\"";
  if (step_ == Step::Confirm) return plan_ == Do::Remove ? "\"Sure you want to hand that back?\"" : "\"Good choice. Shall I wrap it up?\"";
  if (loading_) return view_ == View::Updates ? "\"Let me check for new deliveries.\"" : "\"One second, let me look.\"";
  if (view_ == View::Updates) return rows_.empty() ? "\"Nothing new today.\"" : "\"Fresh stock came in.\"";
  if (view_ == View::Installed) return "\"These are yours already.\"";
  if (view_ == View::Search) return rows_.empty() ? "\"Nothing like that in stock.\"" : "\"Here's what I have.\"";
  return "\"Welcome in. What are you looking for?\"";
}

// look: 0 quiet, 1 main, 2 warning
void Bazaar::button(cairo_t* c, double x, double y, double w, const std::string& label, const std::string& key, int look, std::function<void()> act) {
  bool hot = hover_ == int(spots_.size());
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
  spots_.push_back({x, y, w, 46, std::move(act)});
}

void Bazaar::paintSide(cairo_t* c) {
  double x = kSide + 24, w = kW - x - 28, y = 100;
  cairo_set_source_rgba(c, 1, .9, .75, .10), cairo_rectangle(c, kSide, 92, 1, kH - 92 - 54), cairo_fill(c);
  bool update = busy() || step_ == Step::Done ? job_.what == Do::Update : view_ == View::Updates;
  Row shown;
  if (busy() || step_ == Step::Done) shown = job_.row;
  else if (row()) shown = *row();
  else if (!update) {
    ink(c, .45);
    put(c, loading_ ? "" : view_ == View::Search ? "Try another word, or fewer of them." : "", 16, false, x, 330, w, 3, 1);
    return;
  }
  const Info* i = busy() || step_ == Step::Done ? nullptr : info();

  // Name plate
  if (update) {
    amber(c, .16), rounded(c, x, y, 92, 92, 22), cairo_fill(c);
    amber(c), cairo_set_line_width(c, 6), cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
    cairo_new_path(c), cairo_move_to(c, x + 46, y + 24), cairo_line_to(c, x + 46, y + 60), cairo_move_to(c, x + 30, y + 45), cairo_line_to(c, x + 46, y + 61), cairo_line_to(c, x + 62, y + 45);
    cairo_move_to(c, x + 28, y + 73), cairo_line_to(c, x + 64, y + 73), cairo_stroke(c);
  } else {
    icons_.push_back({shown.name, x, y, 92});
  }
  ink(c);
  double th = put(c, update ? "Update everything" : nameOf(shown), 23, true, x + 108, y + 6, w - 108, 2);
  ink(c, .60);
  std::string from = shown.source == "aur" ? "Community (AUR)" : shown.source == "flatpak" ? "Flatpak" : "CachyOS and Arch";
  put(c, update ? loading_ ? "Checking" : std::to_string(rows_.size()) + (rows_.size() == 1 ? " update" : " updates") : from, 14, false, x + 108, y + 10 + th, w - 108);
  y += 112;

  if (busy()) {
    ink(c);
    y += put(c, job_.asking ? "Your password" : job_.stage, 18, true, x, y, w, 2) + 12;
    if (job_.asking) {
      rounded(c, x, y, w, 48, 13), cairo_set_source_rgba(c, 0, 0, 0, .35), cairo_fill_preserve(c);
      amber(c, .7), cairo_set_line_width(c, 1.5), cairo_stroke(c);
      size_t n = 0;
      for (char ch : password_) n += (ch & 0xC0) != 0x80;
      ink(c);
      for (size_t k = 0; k < std::min<size_t>(n, 24); ++k) cairo_arc(c, x + 22 + double(k) * 13, y + 24, 4, 0, 2 * M_PI), cairo_fill(c);
      amber(c), cairo_rectangle(c, x + 16 + double(std::min<size_t>(n, 24)) * 13, y + 13, 2, 22), cairo_fill(c);
      y += 60;
      if (job_.asked > 1) cairo_set_source_rgb(c, 1, .55, .42);
      else ink(c, .6);
      put(c, job_.asked > 1 ? "That wasn't it. Try again." : "The one you log in with. It goes to sudo only, and is not kept.", 14, false, x, y, w, 2);
      double bw = (w - 10) / 2;
      button(c, x, kH - 112, bw, "Cancel", "Esc", 0, [this] { key(SDL_SCANCODE_ESCAPE, ""); });
      button(c, x + bw + 10, kH - 112, bw, "OK", "Enter", 1, [this] { submit(); });
      return;
    }
    rounded(c, x, y, w, 10, 5), cairo_set_source_rgba(c, 1, .92, .80, .14), cairo_fill(c);
    amber(c);
    if (job_.part >= 0) rounded(c, x, y, std::max(10.0, w * double(job_.part)), 10, 5), cairo_fill(c);
    else {
      double k = .5 + .5 * std::sin(spin_ * .16);
      rounded(c, x + k * w * .72, y, w * .28, 10, 5), cairo_fill(c);
    }
    y += 30;
    int fit = int((kH - 66 - y) / 20);
    size_t from2 = job_.log.size() > size_t(fit) ? job_.log.size() - size_t(fit) : 0;
    for (size_t k = from2; k < job_.log.size(); ++k) ink(c, .30 + .30 * double(k - from2 + 1) / double(job_.log.size() - from2)), put(c, job_.log[k], 12.5, false, x, y, w), y += 20;
    return;
  }

  if (step_ == Step::Done) {
    if (job_.ok) cairo_set_source_rgb(c, .55, .92, .60);
    else if (job_.cancelled) ink(c);
    else cairo_set_source_rgb(c, 1, .55, .42);
    y += put(c, job_.stage, 19, true, x, y, w, 3) + 10;
    ink(c, .7);
    if (!job_.trouble.empty()) y += put(c, job_.trouble, 14, false, x, y, w, 5) + 10;
    if (!job_.ok && !job_.cancelled) {
      for (size_t k = job_.log.size() > 8 ? job_.log.size() - 8 : 0; k < job_.log.size(); ++k) ink(c, .42), put(c, job_.log[k], 12.5, false, x, y, w), y += 20;
    }
    const Info* now = info();
    bool can = job_.ok && job_.what == Do::Install && now && row()->name == job_.row.name && !now->app.empty();
    double bw = (w - 10) / 2;
    auto back = [this] { step_ = Step::Browse, dirty_ = true; };
    if (can) button(c, x, kH - 112, bw, "Back", "", 0, back), button(c, x + bw + 10, kH - 112, bw, "Open", "Enter", 1, [this] { primary(); });
    else button(c, x, kH - 112, w, "Back", "Enter", 0, back);
    return;
  }

  if (step_ == Step::Confirm) {
    bool rem = plan_ == Do::Remove;
    std::string list = i ? i->also : "";
    size_t n = list.empty() ? 0 : size_t(std::count(list.begin(), list.end(), ' ')) + 1;
    ink(c);
    y += put(c, plan_ == Do::Update ? "Update the whole system?" : rem ? "Remove " + nameOf(shown) + "?" : "Install " + nameOf(shown) + "?", 19, true, x, y, w, 2) + 10;
    ink(c, .75);
    std::string note;
    if (plan_ == Do::Update) note = "Updates all " + std::to_string(rows_.size()) + " packages. Restart afterwards if the kernel or graphics driver is among them.";
    else if (n) note = (rem ? "Also removes " : "Also installs ") + std::to_string(n) + (n == 1 ? " package" : " packages") + (rem ? " that only this one needed:" : " it needs:");
    else note = rem ? "Nothing else is affected. Your files and settings stay." : "Nothing else is needed.";
    y += put(c, note, 15, false, x, y, w, 4) + 8;
    ink(c, .5);
    if (plan_ != Do::Update && n) {
      std::string commas;
      for (char ch : list) commas += ch == ' ' ? ", " : std::string(1, ch);
      y += put(c, commas, 13, false, x, y, w, 6) + 10;
    }
    if (shown.source == "aur" && !rem && plan_ != Do::Update) {
      amber(c);
      put(c, "Packages in the AUR are written by other users and not checked by Arch. Only install what you trust.", 14, false, x, y + 4, w, 4);
    }
    double bw = (w - 10) / 2;
    button(c, x, kH - 112, bw, "Back", "Esc", 0, [this] { step_ = Step::Browse, dirty_ = true; });
    button(c, x + bw + 10, kH - 112, bw, plan_ == Do::Update ? "Update" : rem ? "Remove" : "Install", "Enter", rem ? 2 : 1, [this] { run(); });
    return;
  }

  if (update) {
    ink(c, .75);
    put(c, loading_ ? "" : rows_.empty() ? "This system is up to date." : "Programs and the system are updated together, so they keep fitting each other.", 15, false, x, y, w, 4);
    if (!rows_.empty()) button(c, x, kH - 112, w, "Update everything", "Enter", 1, [this] { propose(Do::Update); });
    return;
  }
  ink(c, .85);
  y += put(c, i && !i->about.empty() ? i->about : shown.about, 16, false, x, y, w, 5) + 16;
  if (!i) return;
  auto fact = [&](const char* k, const std::string& v) {
    if (v.empty() || v == "None") return;
    ink(c, .45), put(c, k, 14, false, x, y, 100);
    ink(c, .85), put(c, v, 14, false, x + 100, y, w - 100);
    y += 25;
  };
  fact("Version", i->version), fact("Download", i->installed ? "" : i->download), fact("On disk", i->size), fact("Licence", i->licence), fact("Website", i->url);
  double bw = (w - 10) / 2;
  if (!i->installed) button(c, x, kH - 112, w, "Install", "Enter", 1, [this] { propose(Do::Install); });
  else if (!i->app.empty()) {
    button(c, x, kH - 112, bw, "Remove", "Del", 0, [this] { propose(Do::Remove); });
    button(c, x + bw + 10, kH - 112, bw, "Open", "Enter", 1, [this] { primary(); });
  } else button(c, x, kH - 112, w, "Remove", "Del", 0, [this] { propose(Do::Remove); });
}

void Bazaar::paintAll(cairo_t* c) {
  spots_.clear(), icons_.clear();
  cairo_scale(c, s_, s_);
  glassPanel(c, kW, kH, 24);
  amber(c);
  put(c, "BAZAAR", 27, true, 30, 24, 160);
  ink(c, .62);
  put(c, greeting(), 16, false, 166, 33, 520);

  // Tabs
  double x = kW - 28;
  const char* names[] = {"Popular", "Installed", "Updates"};
  for (int i = 2; i >= 0; --i) {
    double w = 104;
    x -= w;
    bool on = int(view_) == i, hot = hover_ == int(spots_.size());
    if (on || hot) amber(c, on ? .24 : .10), rounded(c, x, 24, w, 38, 12), cairo_fill(c);
    ink(c, on ? 1 : .65);
    put(c, names[i], 15.5, on, x, 33, w, 1, 1);
    spots_.push_back({x, 24, w, 38, [this, i] { show(View(i)); }});
    x -= 6;
  }
  cairo_set_source_rgba(c, 1, .9, .75, .10), cairo_rectangle(c, 0, 80, kW, 1), cairo_fill(c);

  // Search box
  rounded(c, 28, 98, kSide - 52, 50, 14), cairo_set_source_rgba(c, 0, 0, 0, .30), cairo_fill_preserve(c);
  amber(c, query_.empty() ? .22 : .6), cairo_set_line_width(c, 1.3), cairo_stroke(c);
  amber(c), cairo_set_line_width(c, 2.6);
  cairo_new_path(c), cairo_arc(c, 51, 121, 7.5, 0, 2 * M_PI), cairo_stroke(c);
  cairo_move_to(c, 56.5, 126.5), cairo_line_to(c, 63, 133), cairo_stroke(c);
  bool typing = !(busy() && job_.asking);
  ink(c, query_.empty() ? .45 : 1);
  put(c, query_.empty() ? "Type to search for programs" : query_ + (typing ? "▏" : ""), 18, false, 78, 110, kSide - 52 - 110);
  if (loading_)
    for (int k = 0; k < 8; ++k) {
      double a = k * M_PI / 4;
      amber(c, .12 + .88 * (((k - spin_) % 8 + 8) % 8) / 7.0);
      cairo_arc(c, kSide - 52 + std::cos(a) * 9, 123 + std::sin(a) * 9, 2, 0, 2 * M_PI), cairo_fill(c);
    }

  // The shelf
  for (int k = 0; k < kShown && top_ + k < int(rows_.size()); ++k) {
    int i = top_ + k;
    const Row& r = rows_[size_t(i)];
    double y = kListY + k * kRowH;
    bool on = i == sel_, hot = hover_ == int(spots_.size());
    if (on || hot) {
      rounded(c, 20, y + 1, kSide - 40, kRowH - 2, 13), amber(c, on ? .22 : .09), cairo_fill_preserve(c);
      if (on) amber(c, .5), cairo_set_line_width(c, 1.2), cairo_stroke(c);
      else cairo_new_path(c);
    }
    icons_.push_back({r.name, 32, y + 9, 42});
    double tag = 0;
    std::string mark = view_ == View::Updates ? "" : r.installed ? "Installed" : r.source == "aur" ? "AUR" : r.source == "flatpak" ? "Flatpak" : "";
    if (!mark.empty()) {
      tag = r.installed ? 84 : 66;
      rounded(c, kSide - 36 - tag, y + 18, tag, 24, 12);
      if (r.installed) cairo_set_source_rgba(c, .45, .85, .50, .18);
      else ink(c, .12);
      cairo_fill(c);
      if (r.installed) cairo_set_source_rgb(c, .62, .93, .64);
      else ink(c, .75);
      put(c, mark, 12.5, false, kSide - 36 - tag, y + 22, tag, 1, 1);
      tag += 14;
    }
    ink(c);
    put(c, nameOf(r), 17, true, 88, y + 8, kSide - 130 - tag);
    ink(c, .58);
    put(c, r.about, 13.5, false, 88, y + 32, kSide - 130 - tag);
    spots_.push_back({20, y, kSide - 40, kRowH, [this, i] { choose(i), infoAt_ = now_; }, i});
  }
  if (int n = int(rows_.size()); n > kShown) {  // where we are in the list
    double h = kShown * kRowH, b = std::max(30.0, h * kShown / n);
    rounded(c, kSide - 12, kListY + (h - b) * top_ / (n - kShown), 4, b, 2), ink(c, .25), cairo_fill(c);
  }
  if (rows_.empty() && !loading_) {
    ink(c, .5);
    put(c, view_ == View::Updates ? "Everything is up to date" : view_ == View::Search ? "Nothing found for \"" + query_ + "\"" : "The shop is empty. Is there a network connection?", 17, false, 30, 360, kSide - 60, 2, 1);
  }
  paintSide(c);

  // What the keys do
  ink(c, .42);
  put(c, busy() ? job_.asking ? "Enter  go ahead      Esc  cancel" : "Esc  hide, the work goes on" : "Up/Down  choose      Enter  go ahead      Tab  next list      Esc  leave", 13, false, 30, kH - 32, kSide);
}

void Bazaar::draw(Renderer& r, int w, int h) {
  if (!open_) return;
  double s = std::min(h / 860.0, w / 1220.0);
  if (s != s_) s_ = s, dirty_ = true;
  int cw = int(std::ceil(kW * s)), ch = int(std::ceil(kH * s));
  ox_ = std::round((w - cw) / 2.0), oy_ = std::round((h - ch) / 2.0);
  if (dirty_) {
    dirty_ = false;
    r.paint(card_, cw, ch, [this](cairo_t* c) { paintAll(c); });
    r.overlay(w, h);
  }
  if (!shade_.id) {
    r.paint(shade_, 1, 1, [](cairo_t* c) { cairo_set_source_rgb(c, .03, .02, .01), cairo_paint(c); });
    r.overlay(w, h);
  }
  float a = smooth(0, .16f, float(now_ - openedAt_));
  double drop = (1 - a) * 18 * s;
  r.sprite(shade_.id, 0, 0, float(w), float(h), a * .45f);
  r.sprite(card_.id, float(ox_), float(oy_ + drop), float(cw), float(ch), a);
  for (auto& p : icons_) {
    auto [it, fresh] = pics_.try_emplace(p.name);
    if (fresh) {
      it->second.path = iconOf ? iconOf(p.name) : "";
      r.paint(it->second.tex, 128, 128, [&](cairo_t* c) {
        if (!it->second.path.empty() && drawIcon(c, it->second.path, 0, 0, 128)) return;
        V3 k = hashColor(p.name);  // a label with its first letter
        rounded(c, 4, 4, 120, 120, 28), cairo_set_source_rgb(c, k.x * .75, k.y * .75, k.z * .75), cairo_fill(c);
        ink(c, .92);
        std::string l(1, char(std::toupper(static_cast<unsigned char>(p.name[0]))));
        put(c, l, 66, true, 4, 24, 120, 1, 1);
      });
      r.overlay(w, h);
    }
    r.sprite(it->second.tex.id, float(ox_ + p.x * s), float(oy_ + drop + p.y * s), float(p.size * s), float(p.size * s), a);
  }
  if (pics_.size() > 600) {
    for (auto& [k, p] : pics_) glDeleteTextures(1, &p.tex.id);
    pics_.clear();
  }
}

}  // namespace cabin
