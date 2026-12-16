// freedesktop .desktop discovery: which apps exist, which shelf, how to run them.
#pragma once
#include <string>
#include <vector>

namespace cabin {

enum Shelf { kOffice, kInternet, kGames, kDev, kSystem, kMedia, kShelves };
inline const char* const kShelfNames[kShelves] = {"OFFICE", "INTERNET", "GAMES", "DEV", "SYSTEM", "MEDIA"};

struct DesktopApp {
  std::string id, name, comment, exec, icon, path;
  bool terminal = false;
  Shelf shelf = kSystem;
};

// Parses one file. False when it should not appear on a shelf.
bool parseDesktopFile(const std::string& text, const std::string& locale, const std::string& desktopName, DesktopApp* out);
// Expands Exec into argv per the Desktop Entry spec; no shell involved. Empty if malformed.
std::vector<std::string> execToArgv(const DesktopApp&);
std::vector<DesktopApp> scanDesktopApps();
std::string desktopDirsStamp();  // changes when apps are installed or removed
std::string findProgram(const std::string& name);  // PATH lookup, "" if absent

}  // namespace cabin
