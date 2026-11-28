#pragma once

#include <array>
#include <random>

namespace baseline {

constexpr int board_size = 4;
using Board = std::array<std::array<char, board_size>, board_size>;

Board RollBoard(std::mt19937 &random);

} // namespace baseline
