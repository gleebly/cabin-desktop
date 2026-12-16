#include "icons.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;
namespace cabin {
namespace {

std::string env(const char* k, const std::string& def) {
  const char* v = getenv(k);
  return v && *v ? v : def;
}

// Prefer scalable art, then bitmaps near the 128 px the covers need.
int sizeScore(const std::string& path, const std::string& ext) {
  if (ext == ".svg" || ext == ".svgz") {
    if (path.find("symbolic") != std::string::npos) return 1;
    for (auto* small : {"/16/", "/22/", "/24/", "/16x16/", "/22x22/", "/24x24/"}) if (path.find(small) != std::string::npos) return 20;
    return 100;
  }
  for (auto [dir, score] : {std::pair{"128x128", 95}, std::pair{"256x256", 90}, std::pair{"192x192", 88}, std::pair{"512x512", 80}, std::pair{"96x96", 75}, std::pair{"64x64", 60}, std::pair{"48x48", 40}, std::pair{"32x32", 15}})
    if (path.find(dir) != std::string::npos) return score;
  return 10;
}

std::string hostTheme(const std::string& home) {  // KDE's setting; others fall through to the defaults
  std::ifstream f(env("XDG_CONFIG_HOME", home + "/.config") + "/kdeglobals");
  bool in = false;
  for (std::string l; std::getline(f, l);) {
    if (!l.empty() && l[0] == '[') in = l == "[Icons]";
    else if (in && l.rfind("Theme=", 0) == 0) return l.substr(6);
  }
  return "";
}

}  // namespace

void IconIndex::build() {
  built_ = true;
  index_.clear();
  std::string home = env("HOME", "/");
  std::vector<std::string> bases{env("XDG_DATA_HOME", home + "/.local/share"), "/usr/local/share", "/usr/share", "/var/lib/flatpak/exports/share"};
  bases.push_back(bases[0] + "/flatpak/exports/share");
  auto add = [&](const fs::path& p, int themeScore) {
    std::string ext = p.extension().string();
    if (ext != ".svg" && ext != ".png" && ext != ".svgz") return;
    int score = themeScore + sizeScore(p.string(), ext);
    auto& e = index_[p.stem().string()];
    if (e.path.empty() || score > e.score) e = {p.string(), score};
  };
  // An app's own icon in hicolor beats a generic fallback theme, but not the user's theme.
  std::vector<std::pair<std::string, int>> themes{{hostTheme(home), 3000}, {"hicolor", 2000}, {"breeze", 1000}, {"Adwaita", 500}};
  for (auto& b : bases) {
    std::error_code ec;
    for (auto& [t, s] : themes) {
      if (t.empty() || t.find('/') != std::string::npos) continue;
      for (fs::recursive_directory_iterator it(fs::path(b) / "icons" / t, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().string().find("/apps/") != std::string::npos || t != "hicolor") add(it->path(), s);
    }
    ec.clear();
    for (fs::directory_iterator it(fs::path(b) / "pixmaps", ec), end; !ec && it != end; it.increment(ec)) add(it->path(), 0);
  }
}

std::string IconIndex::find(const std::string& icon) {
  if (icon.empty()) return "";
  std::error_code ec;
  if (icon[0] == '/') return fs::exists(icon, ec) ? icon : "";
  if (!built_) build();
  auto it = index_.find(icon);
  if (it == index_.end()) it = index_.find(fs::path(icon).stem().string());  // "name.png" is common but wrong
  return it == index_.end() ? "" : it->second.path;
}

std::string IconIndex::ofPackage(const std::string& name) {
  if (catalogue_.empty()) {
    catalogue_[""];
    std::error_code ec, ec2;
    for (fs::directory_iterator repo("/usr/share/swcatalog/icons", ec), end; !ec && repo != end; repo.increment(ec))
      for (fs::directory_iterator it(repo->path() / "128x128", ec2), stop; !ec2 && it != stop; it.increment(ec2)) {
        // "package_icon.jxl"; of several icons, the one named like the package is the main one
        std::string f = it->path().stem().string();
        auto cut = f.find('_');
        if (cut == std::string::npos) continue;
        auto& e = catalogue_[f.substr(0, cut)];
        if (e.empty() || f.substr(cut + 1) == f.substr(0, cut)) e = it->path().string();
      }
  }
  if (std::string p = find(name); !p.empty()) return p;
  auto it = catalogue_.find(name);
  return it == catalogue_.end() ? "" : it->second;
}

}  // namespace cabin
