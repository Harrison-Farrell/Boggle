#include "Dictionary.h"

#include <cctype>
#include <istream>
#include <stdexcept>

namespace baseline {

Dictionary::Dictionary(std::istream &input) {
  for (std::string word; input >> word;) {
    auto uppercase_word = word;
    for (char &letter : uppercase_word) {
      letter =
          static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
      if (letter < 'A' || letter > 'Z') {
        throw std::invalid_argument(word);
      }
    }
    words_.insert(uppercase_word);
    for (std::size_t length = 1; length <= uppercase_word.size(); ++length) {
      prefixes_.insert(uppercase_word.substr(0, length));
    }
  }
  if (input.bad() || !input.eof()) {
    throw std::runtime_error("Could not read the dictionary");
  }
}

bool Dictionary::Contains(const std::string &word) const {
  return words_.contains(word);
}

bool Dictionary::HasPrefix(const std::string &prefix) const {
  return prefixes_.contains(prefix);
}

} // namespace baseline
