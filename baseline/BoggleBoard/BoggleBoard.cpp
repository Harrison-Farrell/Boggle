#include "BoggleBoard.h"

#include <algorithm>
#include <string_view>

namespace baseline {

Board RollBoard(std::mt19937 &random) {
  std::array<std::string_view, board_size * board_size> dice{
      "AWOTOT", "BOAJBO", "HNZNHL", "ISTOES", "TSDIYT", "PSCAOH",
      "TYTLRE", "ERXIDL", "FSAFPK", "QUIHNM", "SNEIUE", "AEANGE",
      "RVTWEH", "TMUOIC", "WEENGH", "LYVRDE"};
  std::shuffle(dice.begin(), dice.end(), random);

  std::uniform_int_distribution<int> face(0, 5);
  auto die = dice.begin();
  Board board{};
  for (auto &row : board) {
    for (char &tile : row) {
      tile = (*die)[face(random)];
      ++die;
    }
  }
  return board;
}

} // namespace baseline
