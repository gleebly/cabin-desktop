// Ranking for the type-to-find box. Pure logic.
#pragma once
#include <cctype>
#include <string>

namespace cabin {

inline std::string lower(std::string s) {
  for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// 0 = no match. Higher is better: start of name, start of a word, anywhere,
// initials ("sm" for System Monitor), then the description.
inline int matchScore(const std::string& query, const std::string& name, const std::string& comment) {
  std::string q = lower(query), n = lower(name);
  if (q.empty()) return 1;
  auto at = n.find(q);
  if (at == 0) return n.size() == q.size() ? 100 : 90;
  for (; at != std::string::npos; at = n.find(q, at + 1))
    if (!std::isalnum(static_cast<unsigned char>(n[at - 1]))) return 80;
  if (n.find(q) != std::string::npos) return 60;
  std::string initials;
  for (size_t i = 0; i < n.size(); ++i)
    if (std::isalnum(static_cast<unsigned char>(n[i])) && (i == 0 || !std::isalnum(static_cast<unsigned char>(n[i - 1])))) initials += n[i];
  if (q.size() > 1 && initials.rfind(q, 0) == 0) return 50;
  return q.size() > 2 && lower(comment).find(q) != std::string::npos ? 20 : 0;
}

}  // namespace cabin
