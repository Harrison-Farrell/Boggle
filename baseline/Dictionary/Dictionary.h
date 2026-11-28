#pragma once

#include <iosfwd>
#include <string>
#include <unordered_set>

namespace baseline {

class Dictionary {
public:
  explicit Dictionary(std::istream &input);

  bool Contains(const std::string &word) const;
  bool HasPrefix(const std::string &prefix) const;

private:
  std::unordered_set<std::string> words_;
  std::unordered_set<std::string> prefixes_;
};

} // namespace baseline
