// The record player: plays songs and playlists from YouTube. A record is a link and the
// songs behind it; the ones you keep stand on the wall. scripts/music.sh asks YouTube,
// mpv (which uses yt-dlp) makes the sound and quits when Cabin does.
#pragma once
#include <SDL3/SDL_scancode.h>

#include <set>

#include "panel.h"

namespace cabin {

class Music {
 public:
  struct Song { std::string id, title, by; int secs = 0; };  // 0: a live stream
  struct Record { std::string id, url, title; std::vector<Song> songs; };

  std::string script;
  std::function<void(const std::string&)> say;
  std::function<void(const std::string&)> get;  // find a missing program in the Bazaar
  std::function<void()> copied;                 // asks for the clipboard; the answer comes to offer()

  void init();  // the records kept from last time
  void open();
  void close();
  bool isOpen() const { return open_; }
  void key(SDL_Scancode sc, const std::string& text);
  void paste(const std::string& text);  // Ctrl+V
  void offer(const std::string& text);  // what was copied before the panel opened
  void point(float x, float y);
  void click();
  void wheel(int dy);
  void poll(double now);
  void exited(pid_t pid);
  void draw(Renderer& r, int w, int h);
  void shutdown();
  std::string state() const;  // for tests

  // In the room.
  const std::vector<Record>& records() const { return kept_; }
  const Record* on() const { return has_ ? &on_ : nullptr; }  // the record on the player
  const Song* song() const { return has_ ? &on_.songs[size_t(order_[size_t(at_)])] : nullptr; }
  bool playing() const { return has_ && !paused_; }
  bool recent() const { return has_ && (!paused_ || now_ - pausedAt_ < 300); }  // the media keys are for us
  int volume() const { return volume_; }
  float angle() const { return angle_; }  // of the turning record
  float arm() const { return arm_; }      // 0 at rest, 1 at the first song, 2 at the end of the last
  void play(size_t record);
  void playLink(const std::string& link);
  void toggle();
  void skip(int by);
  void louder(int by);
  void remove(size_t record);
  bool isKept(const std::string& id) const;
  std::string missing() const;  // a program we need and do not have
  static std::string brief(const std::string& s, size_t most);
  Renderer::Tex cover(Renderer& r, const Song& s);
  Renderer::Tex disc(Renderer& r);  // the record on the player from above, the cover on its label

 private:
  enum class View { Records, Songs, Found };
  struct Row { std::string title, about; const Song* pic; int secs; };

  void put_(Record r, const std::string& first);
  void load(bool again = false);
  const Song* upcoming() const;
  void nextIs(const std::string& id, const std::string& stream);  // address, tab, from when on
  void start();
  void send(const std::string& json);
  void listen();
  void heard(const std::string& line);
  void ended(bool failed);
  void mix();
  void setPaused(bool p);
  void keep(const Record& r);
  void renew(Record r);
  void save() const;
  void edited(bool now);
  void look(const std::string& link);
  void found();
  Record recordOf(const std::string& out, const std::string& url, std::string* stream = nullptr) const;  // stream: as from nextIs()
  void show(View v);
  void choose(int i);
  void primary();
  int count() const;
  Row row(int i) const;
  bool rowOn(int i) const;
  void paintAll(cairo_t* c);
  void paintSide(cairo_t* c);
  void button(cairo_t* c, double x, double y, double w, const std::string& label, const std::string& key, int look, std::function<void()> act);

  std::vector<Record> kept_;
  Record on_;
  bool has_ = false, paused_ = false, loading_ = false, shuffle_ = false, repeat_ = false;
  bool mixed_ = false;  // this record is being shuffled; the songs you like always start that way
  std::vector<int> order_;
  int at_ = 0, volume_ = 70, fails_ = 0;
  double pos_ = 0, length_ = 0, pausedAt_ = 0;

  pid_t mpv_ = 0;
  int fd_ = -1;
  std::string in_;
  std::string nextId_, nextUrl_;  // the song after this one, found in time so that it starts at once
  double nextFrom_ = 0, startAt_ = 0;  // when YouTube will hand it out, in seconds since 1970; when we may start, on our clock
  std::string play_;                   // what to send then
  bool direct_ = false;           // playing from such an address
  bool again_ = false;            // one attempt at this song has failed already
  int asked_ = 0, entry_ = 0;  // number of our last request to play, and mpv's name for it

  bool open_ = false, dirty_ = true, removing_ = false;
  double now_ = 0, openedAt_ = 0, spinAt_ = 0, findAt_ = 0, shownSecond_ = -1;
  View view_ = View::Records;
  std::string query_, trouble_, copied_, first_, refreshed_;
  bool link_ = false;  // the question under way is about a link
  std::vector<Song> results_;
  int sel_ = 0, top_ = 0, hover_ = -1, spin_ = 0;
  Query find_, fetch_, refresh_, ahead_;
  std::vector<std::string> wanted_, fetching_;
  std::set<std::string> failed_;

  float angle_ = 0, speed_ = 0, arm_ = 0;
  double s_ = 1, ox_ = 0, oy_ = 0, mx_ = -1, my_ = -1;
  std::vector<Spot> spots_;
  struct Pic { Renderer::Tex tex; bool real = false; };
  std::unordered_map<std::string, Pic> pics_;
  Renderer::Tex card_, shade_, disc_;
  std::string discOf_;
  struct Place { Song song; double x, y, size; };
  std::vector<Place> covers_;
};

}  // namespace cabin
