#include "music.h"

#include <fcntl.h>
#include <pango/pangocairo.h>
#include <spawn.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <random>
#include <utility>

#include "desktop.h"
#include "link.h"

extern char** environ;

namespace cabin {
namespace {

constexpr double kW = kPanelW, kH = kPanelH, kSide = 712, kRowH = 60, kListY = 162;
constexpr int kShown = 8;

std::string folder(const char* var, const char* under) {
  const char *v = getenv(var), *h = getenv("HOME");
  return (v && *v ? std::string(v) : std::string(h ? h : "/tmp") + under) + "/cabin";
}
std::string coverFile(const std::string& id) {
  static const std::string dir = folder("XDG_CACHE_HOME", "/.cache") + "/covers";
  return id.empty() ? dir : dir + "/" + id + ".png";
}
std::string clean(std::string s) {  // safe between tabs, on one line
  for (char& c : s) if (static_cast<unsigned char>(c) < ' ') c = ' ';
  return s;
}
std::string clock(double secs) {
  int s = std::max(0, int(secs));
  char b[32];
  if (s >= 3600) snprintf(b, sizeof b, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
  else snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
  return b;
}
std::string songs(size_t n) { return std::to_string(n) + (n == 1 ? " song" : " songs"); }
// The value of a key in one of mpv's messages. Quotes inside strings are escaped there, so
// "key": can only be a key.
std::string field(const std::string& line, const std::string& key) {
  size_t a = line.find("\"" + key + "\":");
  if (a == std::string::npos) return "";
  a = std::min(line.size(), line.find_first_not_of(' ', a + key.size() + 3));
  if (a < line.size() && line[a] == '"') return line.substr(a + 1, line.find('"', a + 1) - a - 1);
  return line.substr(a, line.find_first_of(",}", a) - a);
}

bool playable(const std::string& url) {  // the address of a sound, safe to put in a message to mpv
  return url.starts_with("https://") && url.find("youtube.com/watch") == std::string::npos && std::none_of(url.begin(), url.end(), [](char c) { return c <= ' ' || c == '"' || c == '\\'; });
}

void square(cairo_t* c, const std::string& file, const Music::Song& s, double size) {
  if (!file.empty() && drawIcon(c, file, 0, 0, size)) return;
  V3 k = hashColor(s.id);  // until the cover is here, or if there is none
  cairo_pattern_t* g = cairo_pattern_create_linear(0, 0, size, size);
  cairo_pattern_add_color_stop_rgb(g, 0, k.x, k.y, k.z), cairo_pattern_add_color_stop_rgb(g, 1, k.x * .35, k.y * .35, k.z * .35);
  cairo_set_source(c, g), cairo_paint(c), cairo_pattern_destroy(g);
  cairo_set_source_rgba(c, 1, 1, 1, .16);
  for (double r : {.46, .33, .20}) cairo_set_line_width(c, size * .035), cairo_new_path(c), cairo_arc(c, size * .78, size * .22, size * r, 0, 2 * M_PI), cairo_stroke(c);
  cairo_set_source_rgba(c, 1, 1, 1, .92);
  put(c, s.title, size * .11, true, size * .08, size * .48, size * .84, 3);
}

}  // namespace

std::string Music::brief(const std::string& s, size_t most) {  // in letters, not bytes
  size_t n = 0, i = 0;
  for (; i < s.size(); ++i)
    if ((s[i] & 0xC0) != 0x80 && ++n > most) break;
  if (i >= s.size()) return s;
  std::string t = s.substr(0, i);
  while (!t.empty() && t.back() == ' ') t.pop_back();
  return t + "…";
}
std::string Music::missing() const { return findProgram("mpv").empty() ? "mpv" : findProgram("yt-dlp").empty() ? "yt-dlp" : ""; }

// ---- the records on the wall ------------------------------------------------------

void Music::init() {
  std::ifstream f(folder("XDG_CONFIG_HOME", "/.config") + "/records");
  for (std::string l; std::getline(f, l);) {
    auto p = split(l, '\t');
    if (p[0] == "volume" && p.size() > 1) volume_ = std::clamp(atoi(p[1].c_str()), 0, 100);
    else if (p[0] == "shuffle") shuffle_ = true;
    else if (p[0] == "repeat") repeat_ = true;
    else if (p[0] == "record" && p.size() > 3) kept_.push_back({p[1], p[2], p[3], {}});
    else if (p[0] == "song" && p.size() > 4 && !kept_.empty()) kept_.back().songs.push_back({p[1], p[4], p[3], atoi(p[2].c_str())});
  }
  std::erase_if(kept_, [](auto& r) { return r.songs.empty(); });
}
void Music::save() const {
  std::string dir = folder("XDG_CONFIG_HOME", "/.config");
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  {
    std::ofstream f(dir + "/records.new");
    f << "volume\t" << volume_ << '\n';
    if (shuffle_) f << "shuffle\n";
    if (repeat_) f << "repeat\n";
    for (auto& r : kept_) {
      f << "record\t" << r.id << '\t' << r.url << '\t' << r.title << '\n';
      for (auto& s : r.songs) f << "song\t" << s.id << '\t' << s.secs << '\t' << s.by << '\t' << s.title << '\n';
    }
    if (!f.flush()) return;  // a full disk must not cost the list we have
  }
  std::filesystem::rename(dir + "/records.new", dir + "/records", ec);
}
bool Music::isKept(const std::string& id) const { return std::any_of(kept_.begin(), kept_.end(), [&](auto& r) { return r.id == id; }); }
void Music::keep(const Record& r) {
  if (isKept(r.id)) return;
  kept_.insert(kept_.begin(), r);
  save();
}
void Music::remove(size_t i) {
  if (i >= kept_.size()) return;
  kept_.erase(kept_.begin() + long(i));
  save();
  choose(sel_);
}

// ---- playing -----------------------------------------------------------------------

void Music::play(size_t i) {
  if (i >= kept_.size()) return;
  if (has_ && on_.id == kept_[i].id) { if (paused_) toggle(); return; }
  put_(kept_[i], "");
  // Playlists grow: ask what is in this one now.
  if ((on_.songs.size() > 1 || isLiked(on_.id)) && missing().empty()) refreshed_ = on_.id, ask(refresh_, {script, "look", on_.url});
}
void Music::put_(Record r, const std::string& first) {
  if (r.songs.empty()) return;
  if (auto m = missing(); !m.empty()) { open(); return; }
  on_ = std::move(r), has_ = true, paused_ = false, fails_ = 0;
  mixed_ = shuffle_ || isLiked(on_.id);
  order_.resize(on_.songs.size());
  std::iota(order_.begin(), order_.end(), 0);
  at_ = 0;
  for (size_t i = 0; i < on_.songs.size(); ++i) if (on_.songs[i].id == first) at_ = int(i);
  if (mixed_ && order_.size() > 1) {
    if (first.empty()) at_ = int(std::random_device{}() % order_.size());
    mix();
  }
  load();
}
void Music::mix() {  // the song that plays comes first, the others in any order
  int cur = order_[size_t(at_)];
  std::iota(order_.begin(), order_.end(), 0);
  at_ = cur;
  if (!mixed_) return;
  std::swap(order_[0], order_[size_t(cur)]);
  std::shuffle(order_.begin() + 1, order_.end(), std::mt19937{std::random_device{}()});
  at_ = 0;
}
void Music::renew(Record r) {  // the record that is on has other songs now; the one that plays goes on
  auto same = [](auto& a, auto& b) { return a.id == b.id; };
  if (std::equal(r.songs.begin(), r.songs.end(), on_.songs.begin(), on_.songs.end(), same)) return;
  auto it = std::find_if(r.songs.begin(), r.songs.end(), [&](auto& s) { return s.id == song()->id; });
  if (it == r.songs.end()) return;
  at_ = int(it - r.songs.begin());
  on_ = std::move(r);
  order_.resize(on_.songs.size());
  std::iota(order_.begin(), order_.end(), 0);
  mix();
  if (view_ == View::Songs) choose(sel_);
}

void Music::start() {
  if (fd_ >= 0) return;
  int p[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, p)) return;
  std::vector<std::string> a{"mpv", "--no-config", "--no-terminal", "--idle=yes", "--vid=no", "--force-window=no", "--audio-client-name=Cabin record player",
                             "--input-ipc-client=fd://3", "--ytdl-format=bestaudio/best", "--volume-max=100", "--volume=" + std::to_string(volume_)};
  if (const char* o = getenv("CABIN_MUSIC_AO")) a.push_back(std::string("--ao=") + o);
  std::vector<char*> ap;
  for (auto& s : a) ap.push_back(s.data());
  ap.push_back(nullptr);
  posix_spawn_file_actions_t fa;
  posix_spawnattr_t at;
  posix_spawn_file_actions_init(&fa), posix_spawnattr_init(&at);
  posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_adddup2(&fa, p[1], 3);
  sigset_t def;
  sigemptyset(&def), sigaddset(&def, SIGPIPE);
  posix_spawnattr_setsigdefault(&at, &def);
  posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF);
  if (posix_spawnp(&mpv_, ap[0], &fa, &at, ap.data(), environ)) mpv_ = 0;
  posix_spawn_file_actions_destroy(&fa), posix_spawnattr_destroy(&at);
  ::close(p[1]);
  if (!mpv_) { ::close(p[0]); return; }
  fcntl(p[0], F_SETFL, O_NONBLOCK);
  fd_ = p[0], in_.clear();
  send(R"("observe_property",1,"time-pos")"), send(R"("observe_property",2,"duration")"), send(R"("observe_property",3,"paused-for-cache")");
}
void Music::send(const std::string& command) {
  if (fd_ < 0) return;
  std::string s = "{\"command\":[" + command + "],\"request_id\":" + std::to_string(asked_) + "}\n";
  if (::send(fd_, s.data(), s.size(), MSG_NOSIGNAL) != ssize_t(s.size())) kill(mpv_, SIGKILL);  // it stopped listening; exited() cleans up
}
void Music::load(bool again) {
  start();
  const Song* s = song();
  if (!s) return;
  ++asked_, entry_ = 0;
  again_ = again || (nextId_ == s->id && nextUrl_.empty() && ahead_.fd < 0);  // looking it up counts as one
  loading_ = true, pos_ = 0, length_ = s->secs, paused_ = false;
  direct_ = nextId_ == s->id && !nextUrl_.empty();  // an id has only letters, digits, - and _
  play_ = "\"loadfile\",\"" + (direct_ ? std::exchange(nextUrl_, "") : "https://www.youtube.com/watch?v=" + s->id) + "\",\"replace\"";
  startAt_ = now_ + (direct_ ? std::clamp(nextFrom_ - double(time(nullptr)) + .5, 0., 15.) : 0);
  if (direct_) nextId_.clear();
  send("\"stop\""), send("\"set_property\",\"pause\",false");
  dirty_ = true;
  if (say && !again) say("♪  " + brief(s->title, 60));
}
void Music::nextIs(const std::string& id, const std::string& stream) {
  auto f = split(stream, '\t');
  nextId_ = id, nextUrl_ = playable(f[0]) ? f[0] : "";
  nextFrom_ = f.size() > 1 ? atof(f[1].c_str()) : 0;
}
const Music::Song* Music::upcoming() const {
  size_t n = size_t(at_) + 1;
  return !has_ || (n >= order_.size() && !repeat_) ? nullptr : &on_.songs[size_t(order_[n % order_.size()])];
}
void Music::listen() {
  char b[8192];
  while (fd_ >= 0) {
    ssize_t n = ::read(fd_, b, sizeof b);
    if (n > 0) in_.append(b, size_t(n));
    else if (n < 0 && errno == EINTR) continue;
    else break;  // nothing more for now; if it is gone for good, exited() hears of that
  }
  for (size_t e; (e = in_.find('\n')) != std::string::npos;) {
    std::string l = in_.substr(0, e);
    in_.erase(0, e + 1);
    heard(l);
  }
}
void Music::heard(const std::string& l) {
  std::string ev = field(l, "event"), num = field(l, "playlist_entry_id");
  if (ev.empty()) {
    if (!num.empty() && field(l, "request_id") == std::to_string(asked_)) entry_ = atoi(num.c_str());
  } else if (ev == "property-change") {
    std::string n = field(l, "name"), d = field(l, "data");
    if (n == "paused-for-cache") { if (entry_) loading_ = loading_ && pos_ <= 0 ? true : d == "true", dirty_ = true; }
    else if (d.empty()) return;
    else if (n == "duration") length_ = atof(d.c_str());
    else if (n == "time-pos") { pos_ = atof(d.c_str()); if (loading_ && pos_ > 0) loading_ = false, fails_ = 0, dirty_ = true; }
  } else if (ev == "end-file" && entry_ && atoi(num.c_str()) == entry_) {
    std::string why = field(l, "reason");
    if (why == "eof" || why == "error") ended(why == "error");
  }
}
void Music::ended(bool failed) {
  entry_ = 0, dirty_ = true;
  if (failed && (direct_ || !again_)) { load(true); return; }  // a stale address, or YouTube refused it for no reason
  if (failed) {
    std::string t = brief(song()->title, 40);
    if (++fails_ >= 3 || on_.songs.size() == 1) {
      trouble_ = "YouTube would not play this. If that keeps happening, update yt-dlp in the Bazaar.";
      setPaused(true), loading_ = false, fails_ = 0;
      if (say) say("Could not play " + t);
      return;
    }
    if (say) say("Could not play " + t + ", on to the next");
  }
  if (at_ + 1 < int(order_.size())) ++at_, load();
  else if (repeat_) at_ = 0, mix(), load();
  else at_ = 0, setPaused(true), loading_ = false, pos_ = 0;  // the arm goes back; play starts it again
}
void Music::setPaused(bool p) { paused_ = p, pausedAt_ = now_, dirty_ = true; }
void Music::toggle() {
  if (!has_) return;
  if (paused_ && (!(entry_ || !play_.empty()) || fd_ < 0)) { load(); return; }
  setPaused(!paused_);
  send(std::string("\"set_property\",\"pause\",") + (paused_ ? "true" : "false"));
}
void Music::skip(int by) {
  if (!has_) return;
  int n = int(order_.size());
  if (n == 1 || (by < 0 && pos_ > 4)) {  // back to the start of this song first, as on any player
    if (entry_ && !loading_) { pos_ = 0, send("\"seek\",0,\"absolute\""); if (paused_) toggle(); return; }
    by = 0;
  }
  at_ = ((at_ + by) % n + n) % n;
  fails_ = 0;
  load();
}
void Music::louder(int by) {
  volume_ = std::clamp(volume_ + by, 0, 100);
  send("\"set_property\",\"volume\"," + std::to_string(volume_));
  save(), dirty_ = true;
}
void Music::exited(pid_t pid) {
  for (Query* q : {&find_, &fetch_, &refresh_, &ahead_}) if (q->pid == pid) q->pid = 0;  // the answer may still be in the pipe
  if (pid != mpv_ || pid <= 0) return;
  ::close(fd_);
  fd_ = -1, mpv_ = 0, entry_ = 0;
  if (!has_ || paused_) return;
  setPaused(true), loading_ = false;
  if (say) say("The record player stopped");
}
void Music::shutdown() {
  drop(find_), drop(fetch_), drop(refresh_), drop(ahead_);
  if (fd_ >= 0) ::close(fd_);
  if (mpv_ > 0) kill(-mpv_, SIGTERM);
  fd_ = -1, mpv_ = 0, has_ = false;
}

// ---- asking YouTube ------------------------------------------------------------------

Music::Record Music::recordOf(const std::string& out, const std::string& url, std::string* stream) const {
  Record r;
  r.url = url;
  for (auto& l : split(out, '\n')) {
    auto f = split(l, '\t');
    if (f.size() < 8) continue;
    std::string title = f[7];
    for (size_t i = 8; i < f.size(); ++i) title += " " + f[i];
    if (r.songs.empty()) r.id = f[0], r.title = clean(f[4]);
    if (r.songs.empty() && stream) *stream = f[5] + '\t' + f[6];
    r.songs.push_back({f[1], clean(title), clean(f[3]), atoi(f[2].c_str())});
  }
  if (r.id == "LM") r.title = "Liked songs";
  if ((r.songs.size() == 1 && !isLiked(r.id)) || r.id.empty()) {
    if (!r.songs.empty()) r.id = r.songs[0].id, r.title = r.songs[0].title;
  } else if (r.title.empty()) r.title = r.songs[0].title;
  return r;
}
void Music::look(const std::string& link) {
  Link l = youtubeLink(link);
  if (!l) return;
  trouble_.clear(), copied_.clear();
  findAt_ = 0, first_ = l.song, query_ = l.url, link_ = true;
  ask(find_, {script, "look", l.url});
  dirty_ = true;
}
void Music::playLink(const std::string& link) {
  if (!missing().empty()) { open(); return; }
  if (say) say("Looking for that record");
  look(link);
}
void Music::found() {
  std::string out = std::move(find_.out);
  dirty_ = true;
  if (out.starts_with("error") || out.empty()) {
    std::string why = out.size() > 6 ? out.substr(6, out.find('\n') - 6) : "";
    results_.clear();
    trouble_ = !link_ ? "Could not search. Is there a network connection?" : (isLiked(youtubeLink(query_).list) ? "Could not get the songs you like" : "That link did not work") + (why.empty() ? "." : ": " + why);
    if (link_ && !open_ && say) say(trouble_);
    return;
  }
  std::string stream;
  Record r = recordOf(out, query_, &stream);
  if (!link_) { results_ = std::move(r.songs), view_ = View::Found, sel_ = top_ = 0; return; }
  if (r.songs.empty()) return;
  if (r.songs.size() == 1) drop(ahead_), nextIs(r.songs[0].id, stream);
  bool fresh = !isKept(r.id);
  keep(r);
  query_.clear();
  std::string title = r.title;
  put_(std::move(r), first_);
  if (fresh && say && on_.songs.size() > 1) say(brief(title, 40) + ", " + songs(on_.songs.size()) + ", is on your wall");
  if (open_) show(on_.songs.size() > 1 ? View::Songs : View::Records);
}

void Music::poll(double now) {
  float dt = float(std::clamp(now - now_, 0., .1));
  now_ = now;
  listen();
  if (!play_.empty() && now >= startAt_) send(std::exchange(play_, ""));
  // The platter takes a moment to get going and to stop; the arm moves over first.
  speed_ = std::clamp(speed_ + (playing() ? dt : -dt) * 4, 0.f, 3.49f);  // 33 1/3 rounds a minute
  angle_ = std::fmod(angle_ + speed_ * dt, 6.2831853f);
  float part = has_ && length_ > 0 ? float(std::clamp(pos_ / length_, 0., 1.)) : 0;
  float want = !has_ || (paused_ && !entry_) ? 0 : 1 + std::round((float(at_) + part) / float(order_.size()) * 24) / 24;
  arm_ += std::clamp(want - arm_, -dt * 1.6f, dt * 1.6f);

  if (findAt_ && now >= findAt_) findAt_ = 0, link_ = false, ask(find_, {script, "search", query_});
  if (cabin::read(find_)) found();
  if (cabin::read(refresh_)) {
    for (auto& k : kept_)
      if (Record r = k.id == refreshed_ ? recordOf(refresh_.out, k.url) : Record{}; r.id == k.id && !r.songs.empty()) {
        k = r, save(), dirty_ = true;
        if (has_ && on_.id == r.id) renew(std::move(r));
      }
  }
  if (cabin::read(fetch_)) {
    std::set<std::string> got;
    for (auto& l : split(fetch_.out, '\n')) got.insert(l);
    for (auto& id : fetching_)
      if (!got.count(id)) failed_.insert(id);
      else if (auto it = pics_.find(id); it != pics_.end()) it->second.real = false, glDeleteTextures(1, &it->second.tex.id), pics_.erase(it);
    discOf_.clear(), dirty_ = true;
  }
  if (!wanted_.empty() && fetch_.fd < 0) {
    fetching_ = std::exchange(wanted_, {});
    std::vector<std::string> a{script, "covers", coverFile("")};
    a.insert(a.end(), fetching_.begin(), fetching_.end());
    ask(fetch_, a);
  }
  if (const Song* s = upcoming(); s && playing() && !loading_ && s->id != nextId_) nextId_ = s->id, nextUrl_.clear(), ask(ahead_, {script, "stream", s->id});
  if (cabin::read(ahead_)) {
    nextIs(nextId_, split(ahead_.out, '\n')[0]);
  }
  if (!open_) return;
  if ((find_.fd >= 0 || findAt_ || (loading_ && playing())) && now > spinAt_) spinAt_ = now + .08, ++spin_, dirty_ = true;
  if (double s = std::floor(pos_); s != shownSecond_) shownSecond_ = s, dirty_ = true;
}

std::string Music::state() const {
  std::string s = !has_ ? "off" : loading_ && !paused_ ? "loading" : paused_ ? "paused" : "playing";
  return s + " records=" + std::to_string(kept_.size()) + " song=" + (song() ? song()->id : "-") + " player=" + (!open_ ? "closed" : removing_ ? "removing" : find_.fd >= 0 || findAt_ ? "asking" : view_ == View::Records ? "records" : view_ == View::Songs ? "songs" : "found");
}

// ---- the panel: keys and pointer ----------------------------------------------------

void Music::open() {
  open_ = true, openedAt_ = now_, removing_ = false;
  hover_ = -1, mx_ = my_ = -1;
  if (!query_.empty() && find_.fd < 0) query_.clear();
  trouble_.clear(), copied_.clear(), failed_.clear();
  show(View::Records);
  if (copied) copied();
}
void Music::close() { open_ = false, findAt_ = 0; }
void Music::offer(const std::string& text) {
  Link l = youtubeLink(text);
  if (!l || !open_ || !query_.empty() || isKept(l.list.empty() ? l.song : l.list)) return;
  copied_ = l.url, sel_ = -1, dirty_ = true;
}
void Music::paste(const std::string& text) {
  if (!missing().empty()) return;
  if (youtubeLink(text)) { look(text); return; }
  query_ += brief(clean(text), 100);
  edited(false);
}
void Music::show(View v) {
  view_ = v, removing_ = false, top_ = 0, hover_ = -1, dirty_ = true;
  sel_ = v == View::Songs && has_ ? order_[size_t(at_)] : 0;
  choose(sel_);
}
void Music::edited(bool now) {
  trouble_.clear(), copied_.clear(), dirty_ = true;
  drop(find_);
  findAt_ = 0;
  if (query_.empty()) { results_.clear(); show(View::Records); return; }
  if (youtubeLink(query_)) { if (now) look(query_); return; }
  if (query_.find("://") == std::string::npos && query_.size() > 1) findAt_ = now_ + (now ? 0 : .6);
}
int Music::count() const { return int(view_ == View::Records ? kept_.size() + !isKept("LM") : view_ == View::Found ? results_.size() : has_ ? on_.songs.size() : 0); }
Music::Row Music::row(int i) const {
  if (view_ == View::Records && i == int(kept_.size())) {  // not a record yet
    static const Song likes{"LM", "Liked songs", "", 0};
    return {"Your liked songs", "From YouTube Music, shuffled. Uses the login in your browser.", &likes, -1};
  }
  if (view_ == View::Records) {
    auto& r = kept_[size_t(i)];
    return {r.title, r.songs.size() > 1 ? "Playlist, " + songs(r.songs.size()) : r.songs[0].by, &r.songs[0], r.songs.size() > 1 ? -1 : r.songs[0].secs};
  }
  auto& s = view_ == View::Found ? results_[size_t(i)] : on_.songs[size_t(i)];
  return {s.title, s.by, &s, s.secs};
}
bool Music::rowOn(int i) const {
  if (!has_) return false;
  if (view_ == View::Records && i == int(kept_.size())) return false;
  return view_ == View::Records ? kept_[size_t(i)].id == on_.id : view_ == View::Songs ? order_[size_t(at_)] == i : results_[size_t(i)].id == song()->id;
}
void Music::choose(int i) {
  sel_ = std::clamp(i, copied_.empty() ? 0 : -1, std::max(0, count() - 1));
  top_ = std::clamp(top_, std::max(0, sel_ - kShown + 1), std::max(0, sel_));
  removing_ = false, dirty_ = true;
}
void Music::primary() {
  if (auto m = missing(); !m.empty()) { close(); if (get) get(m); return; }
  if (removing_) { removing_ = false, remove(size_t(sel_)); return; }
  if (youtubeLink(query_)) { if (find_.fd < 0) look(query_); return; }
  if (sel_ < 0 && !copied_.empty()) { look(std::string(copied_)); return; }
  if (sel_ < 0 || sel_ >= count()) return;
  trouble_.clear();
  if (view_ == View::Records && sel_ == int(kept_.size())) {
    if (find_.fd < 0) look(kLikedSongs);
  } else if (view_ == View::Records) {
    play(size_t(sel_));
  } else if (view_ == View::Songs) {
    at_ = int(std::find(order_.begin(), order_.end(), sel_) - order_.begin()), fails_ = 0;
    load();
  } else {
    Song s = results_[size_t(sel_)];
    put_({s.id, "https://www.youtube.com/watch?v=" + s.id, s.title, {s}}, "");
  }
  dirty_ = true;
}

void Music::key(SDL_Scancode sc, const std::string& text) {
  dirty_ = true;
  if (sc == SDL_SCANCODE_ESCAPE) {
    if (removing_) removing_ = false;
    else if (!query_.empty()) query_.clear(), edited(false);
    else close();
  } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) primary();
  else if (sc == SDL_SCANCODE_DOWN) choose(sel_ + 1);
  else if (sc == SDL_SCANCODE_UP) choose(sel_ - 1);
  else if (sc == SDL_SCANCODE_PAGEDOWN) choose(sel_ + kShown);
  else if (sc == SDL_SCANCODE_PAGEUP) choose(sel_ - kShown);
  else if (sc == SDL_SCANCODE_RIGHT) skip(1);
  else if (sc == SDL_SCANCODE_LEFT) skip(-1);
  else if (sc == SDL_SCANCODE_TAB) show(view_ == View::Records && has_ ? View::Songs : View::Records);
  else if (sc == SDL_SCANCODE_DELETE) removing_ = view_ == View::Records && sel_ >= 0 && sel_ < int(kept_.size());
  else if (sc == SDL_SCANCODE_BACKSPACE) { if (!query_.empty()) chop(query_), edited(false); }
  else if (text == " " && query_.empty()) toggle();
  else if (!text.empty() && query_.size() < 200) query_ += text, edited(false);
}
void Music::point(float x, float y) {
  mx_ = (x - ox_) / s_, my_ = (y - oy_) / s_;
  int h = -1;
  for (size_t i = 0; i < spots_.size(); ++i)
    if (auto& p = spots_[i]; mx_ >= p.x && my_ >= p.y && mx_ < p.x + p.w && my_ < p.y + p.h) h = int(i);
  if (h != hover_) hover_ = h, dirty_ = true;
}
void Music::click() {
  if (hover_ >= 0 && hover_ < int(spots_.size())) {
    auto act = spots_[size_t(hover_)].act;
    act();
    dirty_ = true;
  } else if (mx_ < 0 || my_ < 0 || mx_ > kW || my_ > kH) {
    close();
  }
}
void Music::wheel(int dy) {
  if (mx_ > kSide) { louder(-dy * 5); return; }
  top_ = std::clamp(top_ + dy * 2, 0, std::max(0, count() - kShown));
  hover_ = -1, dirty_ = true;
}

// ---- drawing --------------------------------------------------------------------------

Renderer::Tex Music::cover(Renderer& r, const Song& s) {
  if (auto it = pics_.find(s.id); it != pics_.end()) return it->second.tex;
  if (pics_.size() > 150) {
    for (auto& [k, p] : pics_) glDeleteTextures(1, &p.tex.id);
    pics_.clear();
  }
  Pic& p = pics_[s.id];
  std::string file = coverFile(s.id);
  p.real = !access(file.c_str(), R_OK);
  if (!p.real && s.id.size() == 11 && !failed_.count(s.id) && wanted_.size() < 60 && std::find(fetching_.begin(), fetching_.end(), s.id) == fetching_.end()) wanted_.push_back(s.id);
  r.paint(p.tex, 256, 256, [&](cairo_t* c) { square(c, p.real ? file : "", s, 256); });
  return p.tex;
}
Renderer::Tex Music::disc(Renderer& r) {
  const Song* s = song();
  std::string want = s ? s->id : "-";
  if (want == discOf_) return disc_;
  discOf_ = want;
  if (s) cover(r, *s);  // so that it gets fetched
  r.paint(disc_, 512, 512, [&](cairo_t* c) {
    cairo_arc(c, 256, 256, 253, 0, 2 * M_PI), cairo_set_source_rgb(c, .055, .055, .062), cairo_fill(c);
    for (double q = 250; q > 150; q -= 3.1) {  // grooves, with the gaps between songs
      bool gap = int(q / 3.1) % 9 == 0;
      cairo_set_source_rgba(c, 1, 1, 1, gap ? .13 : .045), cairo_set_line_width(c, gap ? 1.6 : 1), cairo_new_path(c), cairo_arc(c, 256, 256, q, 0, 2 * M_PI), cairo_stroke(c);
    }
    for (double a : {-.6, M_PI - .6}) {  // two bright wedges, as light falls on vinyl
      for (int k = 0; k < 14; ++k) {
        double half = .30 * (1 - k / 14.);
        cairo_new_path(c), cairo_arc(c, 256, 256, 250, a - half, a + half), cairo_arc_negative(c, 256, 256, 150, a + half, a - half), cairo_close_path(c);
        cairo_set_source_rgba(c, .9, .95, 1, .013), cairo_fill(c);
      }
    }
    cairo_save(c), cairo_new_path(c), cairo_arc(c, 256, 256, 142, 0, 2 * M_PI), cairo_clip(c);
    if (s) {
      cairo_translate(c, 256 - 143, 256 - 143);
      std::string file = coverFile(s->id);
      square(c, access(file.c_str(), R_OK) ? "" : file, *s, 286);
    } else {
      cairo_set_source_rgb(c, .80, .42, .25), cairo_paint(c);
    }
    cairo_restore(c);
    cairo_set_source_rgba(c, 1, 1, 1, .35), cairo_set_line_width(c, 2), cairo_new_path(c), cairo_arc(c, 256, 256, 142, 0, 2 * M_PI), cairo_stroke(c);
    cairo_set_source_rgb(c, .75, .75, .74), cairo_arc(c, 256, 256, 8, 0, 2 * M_PI), cairo_fill(c);
  });
  return disc_;
}

void Music::button(cairo_t* c, double x, double y, double w, const std::string& label, const std::string& key, int look, std::function<void()> act) {
  panelButton(c, x, y, w, label, key, look, hover_ == int(spots_.size()));
  spots_.push_back({x, y, w, 46, std::move(act)});
}

void Music::paintSide(cairo_t* c) {
  double x = kSide + 24, w = kW - x - 28, y = 100;
  cairo_set_source_rgba(c, 1, .9, .75, .10), cairo_rectangle(c, kSide, 92, 1, kH - 92 - 54), cairo_fill(c);
  auto text = [&](const std::string& t, double px, bool bold, double a, int lines) { ink(c, a); y += put(c, t, px, bold, x, y, w, lines) + 12; };

  if (auto m = missing(); !m.empty()) {
    text("One thing is missing", 21, true, 1, 2);
    text("The record player needs " + m + " to play music from YouTube. The Bazaar has it, and it is a small, free program.", 16, false, .8, 5);
    button(c, x, kH - 112, w, "Get it from the Bazaar", "Enter", 1, [this] { primary(); });
    return;
  }
  if (removing_ && sel_ >= 0 && sel_ < int(kept_.size())) {
    text("Take it off your wall?", 21, true, 1, 2);
    text(kept_[size_t(sel_)].title, 17, true, .9, 3);
    text(isLiked(kept_[size_t(sel_)].id) ? "You still like them on YouTube." : "It stays on YouTube. Paste the link again to get it back.", 15, false, .7, 3);
    double bw = (w - 10) / 2;
    button(c, x, kH - 112, bw, "Keep", "Esc", 0, [this] { removing_ = false; });
    button(c, x + bw + 10, kH - 112, bw, "Remove", "Enter", 2, [this] { primary(); });
    return;
  }
  const Song* s = song();
  if (!s) {
    text("Put something on", 21, true, 1, 1);
    text("1.  In your browser, copy the link of a YouTube video or playlist.", 16, false, .8, 3);
    text("2.  Come back here and press Ctrl+V.", 16, false, .8, 3);
    text("It starts to play, and its record goes on your wall. Or type a song or an artist to search.", 16, false, .8, 5);
    return;
  }
  covers_.push_back({*s, x, y, 188});  // the disc is drawn behind it, see draw()
  y += 204;
  ink(c), y += put(c, s->title, 19, true, x, y, w, 2) + 4;
  ink(c, .65), put(c, s->by, 14.5, false, x, y, w), y += 22;
  ink(c, .45), put(c, on_.songs.size() > 1 ? "Song " + std::to_string(order_[size_t(at_)] + 1) + " of " + std::to_string(on_.songs.size()) + ", " + on_.title : on_.songs[0].secs ? "" : "Live", 13, false, x, y, w);

  // How far it is. Click to go elsewhere.
  y = 426;
  bool live = length_ <= 0;
  rounded(c, x, y, w, 8, 4), cairo_set_source_rgba(c, 1, .92, .80, .14), cairo_fill(c);
  if (!live) {
    double part = std::clamp(pos_ / length_, 0., 1.);
    bool hot = hover_ == int(spots_.size());
    amber(c), rounded(c, x, y, std::max(8.0, w * part), 8, 4), cairo_fill(c);
    if (hot) cairo_arc(c, x + std::max(4.0, w * part), y + 4, 8, 0, 2 * M_PI), cairo_fill(c);
    spots_.push_back({x, y - 8, w, 24, [this, x, w] { if (entry_ && !loading_) pos_ = std::clamp((mx_ - x) / w, 0., 1.) * length_, send("\"seek\"," + std::to_string(pos_) + ",\"absolute\""); }});
  }
  ink(c, .55);
  put(c, loading_ && !paused_ ? "Loading" : clock(pos_), 13, false, x, y + 15, 120), put(c, live ? "Live" : clock(length_), 13, false, x + w - 120, y + 15, 120, 1, 2);

  // Back, play, next
  y = 498;
  double mid = x + w / 2;
  auto round = [&](double cx, double r, int look, std::function<void()> act) {
    bool hot = hover_ == int(spots_.size());
    cairo_new_path(c), cairo_arc(c, cx, y, r, 0, 2 * M_PI);
    if (look) cairo_set_source_rgba(c, .96, .62, .26, hot ? 1 : .90);
    else cairo_set_source_rgba(c, 1, .92, .80, hot ? .20 : .10);
    cairo_fill(c);
    if (look) cairo_set_source_rgb(c, .15, .09, .04);
    else ink(c);
    spots_.push_back({cx - r, y - r, 2 * r, 2 * r, std::move(act)});
  };
  auto arrow = [&](double cx, double s) { cairo_new_path(c), cairo_move_to(c, cx - 6 * s, y - 9), cairo_line_to(c, cx + 8 * s, y), cairo_line_to(c, cx - 6 * s, y + 9), cairo_close_path(c), cairo_fill(c), cairo_rectangle(c, cx + (s > 0 ? 8 : -11), y - 9, 3, 18), cairo_fill(c); };
  round(mid - 78, 25, 0, [this] { skip(-1); }), arrow(mid - 78, -1);
  round(mid + 78, 25, 0, [this] { skip(1); }), arrow(mid + 78, 1);
  round(mid, 33, 1, [this] { toggle(); });
  if (paused_) cairo_move_to(c, mid - 8, y - 14), cairo_line_to(c, mid + 15, y), cairo_line_to(c, mid - 8, y + 14), cairo_close_path(c), cairo_fill(c);
  else cairo_rectangle(c, mid - 11, y - 13, 8, 26), cairo_rectangle(c, mid + 3, y - 13, 8, 26), cairo_fill(c);

  // Shuffle, repeat, keep
  y = 556;
  double pw = (w - 16) / 3;
  auto pill = [&](int k, const std::string& t, bool on, std::function<void()> act) {
    double px = x + k * (pw + 8);
    bool hot = hover_ == int(spots_.size());
    rounded(c, px, y, pw, 34, 17);
    if (on) amber(c, hot ? .36 : .26);
    else cairo_set_source_rgba(c, 1, .92, .80, hot ? .16 : .07);
    cairo_fill(c);
    if (on) amber(c);
    else ink(c, .75);
    put(c, t, 14, on, px, y + 8, pw, 1, 1);
    spots_.push_back({px, y, pw, 34, std::move(act)});
  };
  pill(0, "Shuffle", mixed_, [this] {
    mixed_ = !mixed_, mix();
    if (!isLiked(on_.id)) shuffle_ = mixed_, save();
  });
  pill(1, "Repeat", repeat_, [this] { repeat_ = !repeat_, save(); });
  bool mine = isKept(on_.id);
  pill(2, mine ? "On your wall" : "+ Keep it", mine, [this] { if (!isKept(on_.id)) keep(on_); else if (say) say("It is on your wall already"); });

  // Volume
  y = 618;
  ink(c, .55), put(c, "Volume", 13, false, x, y - 9, 60);
  double vx = x + 62, vw = w - 62 - 44;
  rounded(c, vx, y - 4, vw, 8, 4), cairo_set_source_rgba(c, 1, .92, .80, .14), cairo_fill(c);
  ink(c, .8), rounded(c, vx, y - 4, std::max(8.0, vw * volume_ / 100), 8, 4), cairo_fill(c);
  put(c, std::to_string(volume_) + "%", 13, false, x + w - 44, y - 9, 44, 1, 2);
  spots_.push_back({vx, y - 12, vw, 24, [this, vx, vw] { louder(int(std::lround((mx_ - vx) / vw * 100)) - volume_); }});
}

void Music::paintAll(cairo_t* c) {
  spots_.clear(), covers_.clear();
  cairo_scale(c, s_, s_);
  glassPanel(c, kW, kH, 24);
  amber(c);
  put(c, "RECORDS", 27, true, 30, 24, 180);
  ink(c, .62);
  bool asking = find_.fd >= 0 || findAt_;
  put(c, asking ? link_ ? "Looking up your link" : "Asking YouTube" : has_ ? paused_ ? "Paused" : loading_ ? "Needle down" : "Now playing" : "Music from YouTube", 16, false, 196, 33, 400);

  double x = kW - 28;
  const char* names[] = {"My records", "Songs"};
  for (int i = 1; i >= 0; --i) {
    double w = 118;
    x -= w;
    bool on = int(view_) == i, hot = hover_ == int(spots_.size());
    if (on || hot) amber(c, on ? .24 : .10), rounded(c, x, 24, w, 38, 12), cairo_fill(c);
    ink(c, on ? 1 : .65);
    put(c, names[i], 15.5, on, x, 33, w, 1, 1);
    spots_.push_back({x, 24, w, 38, [this, i] { show(View(i)); }});
    x -= 6;
  }
  cairo_set_source_rgba(c, 1, .9, .75, .10), cairo_rectangle(c, 0, 80, kW, 1), cairo_fill(c);

  // Links and searches
  rounded(c, 28, 98, kSide - 52, 50, 14), cairo_set_source_rgba(c, 0, 0, 0, .30), cairo_fill_preserve(c);
  amber(c, query_.empty() ? .22 : .6), cairo_set_line_width(c, 1.3), cairo_stroke(c);
  amber(c), cairo_set_line_width(c, 2.6);
  cairo_new_path(c), cairo_arc(c, 51, 121, 7.5, 0, 2 * M_PI), cairo_stroke(c);
  cairo_move_to(c, 56.5, 126.5), cairo_line_to(c, 63, 133), cairo_stroke(c);
  ink(c, query_.empty() ? .45 : 1);
  put(c, query_.empty() ? "Paste a YouTube link (Ctrl+V), or type to search" : query_ + "▏", 18, false, 78, 110, kSide - 52 - 110);
  if (asking) spinner(c, kSide - 52, 123, spin_);

  double y = kListY;
  int shown = kShown, n = count();
  if (!copied_.empty()) {  // the link in the clipboard
    bool on = sel_ < 0, hot = hover_ == int(spots_.size());
    rounded(c, 20, y + 1, kSide - 40, kRowH - 2, 13), amber(c, on || hot ? .34 : .20), cairo_fill(c);
    amber(c), cairo_new_path(c), cairo_move_to(c, 45, y + 18), cairo_line_to(c, 64, y + 30), cairo_line_to(c, 45, y + 42), cairo_close_path(c), cairo_fill(c);
    ink(c), put(c, "Play the link you copied", 17, true, 88, y + 8, kSide - 130);
    ink(c, .6), put(c, copied_, 13.5, false, 88, y + 32, kSide - 130);
    spots_.push_back({20, y, kSide - 40, kRowH, [this] { sel_ = -1, primary(); }});
    y += kRowH, --shown;
  }
  for (int k = 0; k < shown && top_ + k < n; ++k, y += kRowH) {
    int i = top_ + k;
    Row r = row(i);
    bool on = i == sel_, hot = hover_ == int(spots_.size()), now = rowOn(i);
    if (on || hot) {
      rounded(c, 20, y + 1, kSide - 40, kRowH - 2, 13), amber(c, on ? .22 : .09), cairo_fill_preserve(c);
      if (on) amber(c, .5), cairo_set_line_width(c, 1.2), cairo_stroke(c);
      else cairo_new_path(c);
    }
    covers_.push_back({*r.pic, 32, y + 8, 44});
    if (now) {  // the one that plays: three bars
      amber(c);
      for (int b = 0; b < 3; ++b) { double h = paused_ ? 5 : 8 + 5 * std::fabs(std::sin(b * 2.1 + shownSecond_)); cairo_rectangle(c, kSide - 130 + b * 7, y + 36 - h, 4, h); }
      cairo_fill(c);
    }
    if (r.secs >= 0) ink(c, .55), put(c, r.secs ? clock(r.secs) : "Live", 14, false, kSide - 106, y + 20, 70, 1, 2);
    if (now) amber(c);
    else ink(c);
    put(c, r.title, 17, true, 88, y + 8, kSide - 130 - 106);
    ink(c, .58);
    put(c, r.about, 13.5, false, 88, y + 32, kSide - 130 - 106);
    spots_.push_back({20, y, kSide - 40, kRowH, [this, i] { choose(i), primary(); }, i});
  }
  if (n > shown) {
    double h = shown * kRowH, b = std::max(30.0, h * shown / n), y0 = kListY + (kShown - shown) * kRowH;
    rounded(c, kSide - 12, y0 + (h - b) * std::min(1., double(top_) / (n - shown)), 4, b, 2), ink(c, .25), cairo_fill(c);
  }
  if (!trouble_.empty()) {
    cairo_set_source_rgb(c, 1, .60, .45);
    put(c, trouble_, 16, false, 60, n ? 590 : 340, kSide - 120, 3, 1);
  } else if ((!n || (view_ == View::Records && kept_.empty())) && !asking) {
    ink(c, .5);
    put(c, view_ == View::Songs ? "No record is on" : view_ == View::Found ? "Nothing found for \"" + query_ + "\"" : "No records yet. Every link you paste becomes one.", 17, false, 30, 360, kSide - 60, 2, 1);
  }
  paintSide(c);
  ink(c, .42);
  put(c, view_ == View::Records ? "Enter  play      Space  pause      Left/Right  back, next      Tab  songs      Del  remove      Esc  leave" : "Enter  play      Space  pause      Left/Right  back, next      Tab  my records      Esc  leave", 13, false, 30, kH - 32, kW - 60);
}

void Music::draw(Renderer& r, int w, int h) {
  if (!open_) return;
  double s = std::min(h / 860.0, w / 1220.0);
  if (s != s_) s_ = s, dirty_ = true;
  int cw = int(std::ceil(kW * s)), ch = int(std::ceil(kH * s));
  ox_ = std::round((w - cw) / 2.0), oy_ = std::round((h - ch) / 2.0);
  if (dirty_) {
    dirty_ = false;
    r.paint(card_, cw, ch, [this](cairo_t* c) { paintAll(c); });
  }
  if (!shade_.id) r.paint(shade_, 1, 1, [](cairo_t* c) { cairo_set_source_rgb(c, .03, .02, .01), cairo_paint(c); });
  GLuint vinyl = disc(r).id;
  std::vector<GLuint> tex;
  for (auto& p : covers_) tex.push_back(cover(r, p.song).id);
  r.overlay(w, h);
  float a = smooth(0, .16f, float(now_ - openedAt_));
  double drop = (1 - a) * 18 * s;
  r.sprite(shade_.id, 0, 0, float(w), float(h), a * .45f);
  r.sprite(card_.id, float(ox_), float(oy_ + drop), float(cw), float(ch), a);
  auto at = [&](GLuint t, double x, double y, double size, float turn) { r.sprite(t, float(ox_ + x * s), float(oy_ + drop + y * s), float(size * s), float(size * s), a, turn); };
  for (size_t i = 0; i < covers_.size(); ++i) {
    auto& p = covers_[i];
    if (p.size > 100) at(vinyl, p.x + p.size * .42, p.y + 3, p.size - 6, angle_);
    at(tex[i], p.x, p.y, p.size, 0);
  }
}

}  // namespace cabin
