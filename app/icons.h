// Finds app icons in the installed icon themes.
#pragma once
#include <string>
#include <unordered_map>

namespace cabin {

class IconIndex {
 public:
  // Path of an SVG or PNG for a .desktop Icon value, "" if there is none.
  std::string find(const std::string& icon);
  void refresh() { built_ = false; }  // after apps were installed

 private:
  void build();
  bool built_ = false;
  struct Entry { std::string path; int score; };
  std::unordered_map<std::string, Entry> index_;
};

}  // namespace cabin
