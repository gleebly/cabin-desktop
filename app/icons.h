// Finds app icons in the installed icon themes. Going through those takes a while, so it
// is done in the background; only the first question waits for it.
#pragma once
#include <future>
#include <optional>
#include <string>
#include <unordered_map>

namespace cabin {

class IconIndex {
 public:
  void refresh();  // at the start, and after apps were installed
  bool renewed();  // true once, when that is done: answers may have changed. Until then they are the old ones
  // Path of an SVG or PNG for a .desktop Icon value, "" if there is none.
  std::string find(const std::string& icon);
  // The same for a package that need not be installed, from the software catalogue.
  std::string ofPackage(const std::string& name);

 private:
  struct Entry { std::string path; int score; };
  struct Index {
    std::unordered_map<std::string, Entry> icons;
    std::unordered_map<std::string, std::string> catalogue;  // by package
  };
  static Index build(const std::string& theme, const std::string& userData);
  const Index& index();
  std::optional<Index> index_;
  std::future<Index> next_;
  bool again_ = false;  // asked to refresh while doing so
};

}  // namespace cabin
