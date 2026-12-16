// The Bazaar: a panel over the room for finding, installing and removing software.
// scripts/bazaar.sh does the work. Questions run in the background; changes run on a
// terminal of their own, so sudo can ask for the password, which is typed here.
#pragma once
#include <SDL3/SDL_scancode.h>
#include <sys/types.h>

#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "render.h"

namespace cabin {

class Bazaar {
 public:
  std::string script;
  std::function<void(const std::string&)> say;              // when the panel is closed
  std::function<std::string(const std::string&)> iconOf;    // path for a package name
  std::function<void(const std::string&)> start;            // run an app by its desktop file

  void open(const std::string& query = "");
  void close();
  bool isOpen() const { return open_; }
  bool busy() const { return job_.pid > 0; }
  std::string jobName() const { return job_.title; }

  void key(SDL_Scancode sc, const std::string& text);  // text: what the key types, if anything
  void point(float x, float y);                        // screen pixels
  void click();
  void wheel(int dy);

  void poll(double now);
  void exited(pid_t pid, int status);
  void draw(Renderer& r, int w, int h);
  std::string state() const;  // for tests

 private:
  struct Row { std::string source, name, version, title, about; bool installed = false; };
  struct Info { std::string version, about, url, licence, download, size, also, app; bool installed = false; };
  enum class View { Popular, Installed, Updates, Search };
  enum class Step { Browse, Confirm, Done };
  enum class Do { Install, Remove, Update };
  struct Query { pid_t pid = 0; int fd = -1; std::string out; };
  struct Job {
    pid_t pid = 0;
    int fd = -1;
    Do what = Do::Install;
    Row row;
    std::string title, raw, line, stage, trouble;
    std::deque<std::string> log;
    float part = -1;  // 0..1 of the current stage, -1 unknown
    int asked = 0;    // times the password was asked for
    bool asking = false, ok = false, cancelled = false;
  };
  struct Spot { double x, y, w, h; std::function<void()> act; int row = -1; };

  void show(View v);
  void ask(Query& q, const std::vector<std::string>& args);
  void drop(Query& q);
  bool read(Query& q);  // true once, when the answer is complete
  void choose(int i);
  void edited();
  void primary();
  void propose(Do what);
  void run();
  void jobOutput();
  void jobLine(std::string s);
  void submit();
  const Row* row() const { return sel_ >= 0 && sel_ < int(rows_.size()) ? &rows_[size_t(sel_)] : nullptr; }
  const Info* info() const;
  static std::string id(const Row& r) { return r.source + "/" + r.name; }
  static std::string nameOf(const Row& r) { return r.title.empty() ? r.name : r.title; }
  std::string greeting() const;
  void paintAll(cairo_t* c);
  void paintSide(cairo_t* c);
  void button(cairo_t* c, double x, double y, double w, const std::string& label, const std::string& key, int look, std::function<void()> act);

  bool open_ = false, dirty_ = true;
  double now_ = 0, openedAt_ = 0, listAt_ = 0, infoAt_ = 0, spinAt_ = 0;
  View view_ = View::Popular;
  Step step_ = Step::Browse;
  Do plan_ = Do::Install;
  std::string query_, password_;
  std::vector<Row> rows_;
  std::unordered_map<std::string, Info> infos_;
  std::string infoFor_;
  int sel_ = 0, top_ = 0, hover_ = -1, spin_ = 0;
  bool loading_ = false;
  Query list_, detail_;
  Job job_;

  // Screen placement of the last drawing, for the pointer.
  double s_ = 1, ox_ = 0, oy_ = 0, mx_ = -1, my_ = -1;
  std::vector<Spot> spots_;
  Renderer::Tex card_, shade_;
  struct Pic { std::string path; Renderer::Tex tex; };
  std::unordered_map<std::string, Pic> pics_;
  struct Place { std::string name; double x, y, size; };
  std::vector<Place> icons_;
};

}  // namespace cabin
