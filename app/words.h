// Reading what other programs send us: notifications, mpv's messages, pacman's output.
// Pure logic, and careful, as anyone may have written it.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace cabin {

inline std::string utf8(uint32_t c) {
  if (c < 32 || (c >= 0xD800 && c < 0xE000) || c > 0x10FFFF) return " ";
  if (c < 0x80) return {char(c)};
  if (c < 0x800) return {char(0xC0 | c >> 6), char(0x80 | (c & 63))};
  if (c < 0x10000) return {char(0xE0 | c >> 12), char(0x80 | (c >> 6 & 63)), char(0x80 | (c & 63))};
  return {char(0xF0 | c >> 18), char(0x80 | (c >> 12 & 63)), char(0x80 | (c >> 6 & 63)), char(0x80 | (c & 63))};
}

inline std::string oneLine(std::string s) {
  for (char& c : s) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  return s;
}
inline std::string shorten(const std::string& s, size_t most) {  // in bytes, never half a character
  if (s.size() <= most) return s;
  size_t n = most - 3;
  while (n && (s[n] & 0xC0) == 0x80) --n;
  return s.substr(0, n) + "...";
}

// Text with simple markup, as notifications carry it, without the markup. A lone < stays.
inline std::string plainText(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '<' && i + 1 < s.size() && (s[i + 1] == '/' || std::isalpha(static_cast<unsigned char>(s[i + 1]))))
      if (size_t e = s.find('>', i); e != std::string::npos) { i = e; continue; }
    if (s[i] == '&')
      if (size_t e = s.find(';', i); e != std::string::npos && e - i < 12) {
        std::string n = s.substr(i + 1, e - i - 1), to;
        for (auto [name, c] : {std::pair{"lt", "<"}, std::pair{"gt", ">"}, std::pair{"quot", "\""}, std::pair{"apos", "'"}, std::pair{"amp", "&"}}) if (n == name) to = c;
        if (n.size() > 1 && n[0] == '#') {
          bool hex = n[1] == 'x' || n[1] == 'X';
          char* end;
          const char* from = n.c_str() + (hex ? 2 : 1);
          unsigned long c = std::isxdigit(static_cast<unsigned char>(*from)) ? std::strtoul(from, &end, hex ? 16 : 10) : 0;
          if (c && !*end) to = utf8(uint32_t(std::min(c, 0x110000ul)));
        }
        if (!to.empty()) { o += to, i = e; continue; }
      }
    o += s[i];
  }
  return oneLine(o);
}

// The value of a key in a JSON message, at any depth, "" if it is not there or holds more
// than one value.
inline std::string jsonField(const std::string& s, const std::string& key) {
  auto blank = [&](size_t i) { while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i; return i; };
  auto text = [&](size_t& i) {  // from after its first quote to after its last
    std::string o;
    for (; i < s.size() && s[i] != '"'; ++i) {
      if (s[i] != '\\' || i + 1 == s.size()) { o += s[i]; continue; }
      switch (char c = s[++i]) {
        case 'n': case 'r': case 't': case 'b': case 'f': o += ' '; break;
        case 'u': o += utf8(uint32_t(std::strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16))), i = std::min(i + 4, s.size() - 1); break;
        default: o += c;
      }
    }
    ++i;
    return o;
  };
  for (size_t i = 0; i < s.size();) {
    if (s[i++] != '"') continue;
    std::string k = text(i);
    size_t v = blank(i);
    if (v >= s.size() || s[v] != ':') continue;  // a value, not a key
    v = blank(v + 1);
    if (k != key) { i = v; continue; }
    if (v >= s.size() || s[v] == '{' || s[v] == '[') return "";
    if (s[v] == '"') return text(++v);
    return s.substr(v, s.find_first_of(",}] \r\n", v) - v);
  }
  return "";
}

inline bool songId(const std::string& s) {  // it becomes part of commands and file names
  return s.size() == 11 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '-' || c == '_'; });
}

// What follows "error:" in a line, "" if it is not such a line or says nothing.
inline std::string errorText(const std::string& s) {
  if (!s.starts_with("error:")) return "";
  size_t a = s.find_first_not_of(' ', 6);
  return a == std::string::npos ? "" : s.substr(a);
}

// "[E]  Use TV" as a key and plain text, for drawing.
struct Piece { std::string s; bool key; int w = 0; };
inline std::vector<Piece> keyPieces(const std::string& s) {
  std::vector<Piece> out;
  std::string plain;
  for (size_t i = 0; i < s.size();) {
    size_t e = s[i] == '[' ? s.find(']', i) : std::string::npos;
    if (e == std::string::npos || e == i + 1 || e - i > 16) { plain += s[i++]; continue; }
    if (!plain.empty()) out.push_back({plain, false}), plain.clear();
    out.push_back({s.substr(i + 1, e - i - 1), true});
    i = e + 1;
  }
  if (!plain.empty()) out.push_back({plain, false});
  return out;
}

// The letter on a key: by layout, or on a layout without Latin letters by where it is.
// key: an SDL keycode, sc: an SDL scancode.
inline uint32_t letterOf(uint32_t key, int sc) { return key >= 128 && sc >= 4 && sc < 30 ? uint32_t('a' + sc - 4) : key; }

}  // namespace cabin
