#include "BoggleSolver.h"

#include <cctype>

namespace baseline {
namespace {

using Visited = std::array<std::array<bool, board_size>, board_size>;

void Search(const Board &board, const Dictionary &dictionary, int row, int col,
            Visited &visited, std::string &word, std::set<std::string> &found) {
  if (row < 0 || row >= board_size || col < 0 || col >= board_size ||
      visited[row][col]) {
    return;
  }

  const auto previous_length = word.size();
  const auto tile = static_cast<unsigned char>(board[row][col]);
  const char letter = static_cast<char>(std::toupper(tile));
  word += letter;
  if (letter == 'Q') {
    word += 'U';
  }

  // Stop exploring as soon as no dictionary word can start with this path.
  if (dictionary.HasPrefix(word)) {
    if (word.size() >= 3 && dictionary.Contains(word)) {
      found.insert(word);
    }

    visited[row][col] = true;
    for (int dr = -1; dr <= 1; ++dr) {
      for (int dc = -1; dc <= 1; ++dc) {
        Search(board, dictionary, row + dr, col + dc, visited, word, found);
      }
    }
    visited[row][col] = false;
  }
  word.resize(previous_length);
}

} // namespace

std::set<std::string> Solve(const Board &board, const Dictionary &dictionary) {
  Visited visited{};
  std::string word;
  std::set<std::string> found;
  for (int row = 0; row < board_size; ++row) {
    for (int col = 0; col < board_size; ++col) {
      Search(board, dictionary, row, col, visited, word, found);
    }
  }
  return found;
}

} // namespace baseline
