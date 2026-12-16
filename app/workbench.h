// What Cabin's own screens show: the three on the workbench, the clock on the wall, and
// the TV when no app is on it.
#pragma once
#include <sys/types.h>

#include <array>
#include <deque>
#include <string>

#include "render.h"

typedef struct _cairo_surface cairo_surface_t;

namespace cabin {

// The load of this computer, and facts about it.
class Workbench {
 public:
  void watch(dev_t gpu);      // the graphics card whose load to show; 0: the first that tells
  void sample();              // once a second
  void paint(Renderer& r);    // does nothing if there is nothing new
  Tex gauges, graph, facts;

 private:
  float cpu_ = 0, ram_ = 0, gpu_ = -1;
  unsigned long long idle0_ = 0, total0_ = 0;
  std::string gpuPath_;
  std::deque<std::array<float, 3>> history_;
  bool stale_ = true;
};

class WallClock {
 public:
  ~WallClock();
  void tick();
  void paint(Renderer& r);      // the one on the wall
  Tex picture(Renderer& r);     // the time over hills under an aurora, for the TV
  Tex wall;

 private:
  std::string time_, day_, longDay_, now_, onWall_, onTv_;  // the last three: what it is, and what was painted
  cairo_surface_t* hills_ = nullptr;  // takes a while to draw and never changes
  Tex tv_;
};

}  // namespace cabin
