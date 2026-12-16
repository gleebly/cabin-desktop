#include "desktop.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "search.h"

namespace fs = std::filesystem;
namespace cabin {
namespace {

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  std::stringstream ss(s);
  for (std::string t; std::getline(ss, t, sep);) if (!t.empty()) out.push_back(t);
  return out;
}

std::string unescape(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '\\' || i + 1 == s.size()) { o += s[i]; continue; }
    char c = s[++i];
    if (c == 's') o += ' ';
    else if (c == 'n') o += '\n';
    else if (c == 't') o += '\t';
    else if (c == 'r') o += '\r';
    else if (c == '\\') o += '\\';
    else { o += '\\'; o += c; }
  }
  return o;
}

std::string env(const char* k, const char* def) {
  const char* v = getenv(k);
  return v && *v ? v : def;
}

Shelf classify(const std::vector<std::string>& cats) {
  auto has = [&](std::initializer_list<const char*> names) {
    for (auto* n : names) if (std::find(cats.begin(), cats.end(), n) != cats.end()) return true;
    return false;
  };
  if (has({"Game"})) return kGames;
  if (has({"Development"})) return kDev;
  if (has({"TerminalEmulator", "PackageManager", "Settings"})) return kSystem;
  if (has({"Network", "WebBrowser"})) return kInternet;
  if (has({"AudioVideo", "Audio", "Video", "Graphics"})) return kMedia;
  if (has({"Office", "Education", "TextEditor"})) return kOffice;
  return kSystem;
}

}  // namespace

std::string findProgram(const std::string& n) {
  auto runs = [](const std::string& p) {  // a folder may be "executable" too
    struct stat st;
    return !access(p.c_str(), X_OK) && !stat(p.c_str(), &st) && S_ISREG(st.st_mode);
  };
  if (n.empty()) return "";
  if (n.find('/') != std::string::npos) return runs(n) ? n : "";
  for (auto& d : split(env("PATH", "/usr/local/bin:/usr/bin"), ':'))
    if (auto p = d + "/" + n; runs(p)) return p;
  return "";
}

bool parseDesktopFile(const std::string& text, const std::string& locale, const std::string& desktopName, DesktopApp* out) {
  std::map<std::string, std::string> kv;
  std::stringstream ss(text);
  bool in = false;
  for (std::string line; std::getline(ss, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    if (line[0] == '[') { in = line == "[Desktop Entry]"; continue; }
    auto eq = line.find('=');
    if (!in || eq == std::string::npos) continue;
    std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    while (!k.empty() && k.back() == ' ') k.pop_back();
    v.erase(0, v.find_first_not_of(' ') == std::string::npos ? v.size() : v.find_first_not_of(' '));
    kv.emplace(k, unescape(v));
  }
  auto get = [&](const char* k) { auto it = kv.find(k); return it == kv.end() ? std::string() : it->second; };
  auto localized = [&](const std::string& k) {
    std::string l = locale.substr(0, locale.find('.'));
    for (auto& c : {l, l.substr(0, l.find('_'))})
      if (auto it = kv.find(k + "[" + c + "]"); it != kv.end()) return it->second;
    return get(k.c_str());
  };
  auto lists = [&](const char* k) { auto v = split(get(k), ';'); return std::find(v.begin(), v.end(), desktopName) != v.end(); };
  if (get("Type") != "Application" || get("NoDisplay") == "true" || get("Hidden") == "true") return false;
  if (get("Exec").empty() || get("Name").empty()) return false;
  if (!get("OnlyShowIn").empty() && !lists("OnlyShowIn")) return false;
  if (lists("NotShowIn")) return false;
  if (auto t = get("TryExec"); !t.empty() && findProgram(t).empty()) return false;
  out->name = localized("Name");
  out->comment = localized("Comment");
  out->exec = get("Exec");
  out->icon = get("Icon");
  out->path = get("Path");
  out->terminal = get("Terminal") == "true";
  out->shelf = classify(split(get("Categories"), ';'));
  return true;
}

std::vector<std::string> execToArgv(const DesktopApp& a) {
  std::vector<std::string> argv;
  std::string cur;
  bool has = false, quoted = false;
  auto flush = [&] { if (has) argv.push_back(cur); cur.clear(); has = false; };
  const std::string& e = a.exec;
  for (size_t i = 0; i < e.size(); ++i) {
    char c = e[i];
    if (quoted) {
      if (c == '"') quoted = false;
      else if (c == '\\' && i + 1 < e.size()) cur += e[++i];
      else cur += c;
    } else if (c == '"') {
      quoted = has = true;
    } else if (c == ' ' || c == '\t') {
      flush();
    } else if (c == '%' && i + 1 < e.size()) {
      switch (e[++i]) {
        case '%': cur += '%'; has = true; break;
        case 'c': cur += a.name; has = true; break;
        case 'i':
          flush();
          if (!a.icon.empty()) argv.insert(argv.end(), {"--icon", a.icon});
          break;
        default: break;  // %f %F %u %U need files we don't have; the rest are deprecated
      }
    } else {
      cur += c;
      has = true;
    }
  }
  if (quoted) return {};
  flush();
  return argv;
}

static std::vector<std::string> dataDirs() {
  std::vector<std::string> dirs{env("XDG_DATA_HOME", (env("HOME", "/") + "/.local/share").c_str())};
  for (auto& d : split(env("XDG_DATA_DIRS", "/usr/local/share:/usr/share"), ':')) dirs.push_back(d);
  // Flatpak exports are normally in XDG_DATA_DIRS, but not in bare sessions.
  dirs.push_back(dirs[0] + "/flatpak/exports/share");
  dirs.push_back("/var/lib/flatpak/exports/share");
  return dirs;
}

std::string desktopDirsStamp() {
  std::string s;
  for (auto& d : dataDirs()) {
    std::error_code ec;
    fs::path base = fs::path(d) / "applications";
    auto add = [&](const fs::path& p) {
      auto t = fs::last_write_time(p, ec);
      if (!ec) s += std::to_string(t.time_since_epoch().count()) + ";";
      ec.clear();
    };
    add(base);
    for (fs::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) if (it->is_directory(ec)) add(it->path());
  }
  return s;
}

std::vector<DesktopApp> scanDesktopApps() {
  auto dirs = dataDirs();
  std::string locale = env("LC_ALL", env("LC_MESSAGES", env("LANG", "C").c_str()).c_str());
  std::set<std::string> seen;  // earlier directories override later ones, even to hide
  std::vector<DesktopApp> apps;
  for (auto& d : dirs) {
    std::error_code ec;
    fs::path base = fs::path(d) / "applications";
    for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
      if (it->path().extension() != ".desktop") continue;
      std::string id = it->path().lexically_relative(base).string();
      std::replace(id.begin(), id.end(), '/', '-');
      if (!seen.insert(id).second) continue;
      std::ifstream f(it->path());
      std::stringstream ss;
      ss << f.rdbuf();
      DesktopApp a;
      a.id = id;
      if (parseDesktopFile(ss.str(), locale, "Cabin", &a)) apps.push_back(a);
    }
  }
  std::sort(apps.begin(), apps.end(), [](auto& a, auto& b) { return std::pair(lower(a.name), a.name) < std::pair(lower(b.name), b.name); });
  return apps;
}

}  // namespace cabin
