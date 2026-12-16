// Finds app icons in the installed icon themes.
#pragma once
#include <string>
#include <unordered_map>

namespace cabin {

class IconIndex {
 public:
  // Path of an SVG or PNG for a .desktop Icon value, "" if there is none.
  std::string find(const std::string& icon);
  // The same for a package that need not be installed, from the software catalogue.
  std::string ofPackage(const std::string& name);
  void refresh() { built_ = false; }  // after apps were installed

 private:
  void build();
  bool built_ = false;
  struct Entry { std::string path; int score; };
  std::unordered_map<std::string, Entry> index_;
  std::unordered_map<std::string, std::string> catalogue_;  // by package
};

}  // namespace cabin
