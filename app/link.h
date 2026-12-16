// Links to YouTube, as people copy them.
#pragma once
#include <algorithm>
#include <string>

namespace cabin {

struct Link { std::string url, song, list; explicit operator bool() const { return !url.empty(); } };

inline std::string linkPart(const std::string& s, size_t from) {  // an id: letters, digits, - and _
  size_t e = from;
  while (e < s.size() && (isalnum(static_cast<unsigned char>(s[e])) || s[e] == '-' || s[e] == '_')) ++e;
  return s.substr(from, e - from);
}

// Reads one link, with or without https:// and spaces around it. Empty if it is anything else.
inline Link youtubeLink(std::string s) {
  auto blank = [](unsigned char c) { return c <= ' '; };
  s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), blank));
  s.erase(std::find_if_not(s.rbegin(), s.rend(), blank).base(), s.end());
  if (s.size() > 2000 || std::any_of(s.begin(), s.end(), blank)) return {};
  for (const char* p : {"https://", "http://"}) if (s.starts_with(p)) s = s.substr(std::string(p).size());
  size_t slash = s.find('/');
  if (slash == std::string::npos) return {};
  std::string host = s.substr(0, slash), path = s.substr(slash);
  std::transform(host.begin(), host.end(), host.begin(), [](unsigned char c) { return char(tolower(c)); });
  for (const char* p : {"www.", "m.", "music."}) if (host.starts_with(p)) { host = host.substr(std::string(p).size()); break; }
  Link l;
  if (host == "youtu.be") l.song = linkPart(path, 1);
  else if (host == "youtube.com") {
    for (const char* p : {"/shorts/", "/live/", "/embed/", "/v/"}) if (path.starts_with(p)) l.song = linkPart(path, std::string(p).size());
  } else return {};
  for (size_t q = path.find('?'); q != std::string::npos; q = path.find('&', q + 1)) {
    if (!path.compare(q + 1, 2, "v=")) l.song = linkPart(path, q + 3);
    if (!path.compare(q + 1, 5, "list=")) l.list = linkPart(path, q + 6);
  }
  if (l.song.size() != 11) l.song.clear();
  bool other = host == "youtube.com" && (path.starts_with("/@") || path.starts_with("/channel/") || path.starts_with("/c/") || path.starts_with("/user/"));
  if (l.song.empty() && l.list.empty() && !other) return {};
  l.url = "https://" + (host == "youtu.be" ? host : "www." + host) + path;
  return l;
}

// The lists of what you like, which only you can see: LM has the songs, LL has any video.
inline constexpr const char* kLikedSongs = "https://www.youtube.com/playlist?list=LM";
inline bool isLiked(const std::string& list) { return list == "LM" || list == "LL"; }

}  // namespace cabin
