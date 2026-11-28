#include "BoggleBoard.h"

// system includes
#include <cstdint>
#include <iostream>
#include <numeric>
#include <random>

BoggleBoard::BoggleBoard() : BoggleBoard(std::random_device{}()) {}

BoggleBoard::BoggleBoard(uint32_t random_seed) {
  // Expand the 32-bit seed into 256 well-mixed state bits via SplitMix64.
  constexpr uint64_t SPLITMIX64_GOLDEN_RATIO_INCREMENT = 0x9e3779b97f4a7c15ULL;
  uint64_t splitmix_counter = random_seed;
  for (uint64_t &rng_state_word : rng_state_) {
    splitmix_counter += SPLITMIX64_GOLDEN_RATIO_INCREMENT;
    uint64_t mixed_bits = splitmix_counter;
    mixed_bits = (mixed_bits ^ (mixed_bits >> 30)) * 0xbf58476d1ce4e5b9ULL;
    mixed_bits = (mixed_bits ^ (mixed_bits >> 27)) * 0x94d049bb133111ebULL;
    rng_state_word = mixed_bits ^ (mixed_bits >> 31);
  }
  std::iota(dice_order_.begin(), dice_order_.end(), uint8_t{0});
  Shuffle();
}

char BoggleBoard::GetCharAtIndex(uint32_t row_index,
                                 uint32_t column_index) const {
  if (row_index < BOARD_HEIGHT && column_index < BOARD_WIDTH) {
    return board_[(row_index * BOARD_WIDTH) + column_index];
  }
  return '\0';
}

void BoggleBoard::PrintBoard() const {
  std::cout << "\n----- Boggle Board -----\n";
  for (uint32_t row_index = 0; row_index < BOARD_HEIGHT; ++row_index) {
    for (uint32_t column_index = 0; column_index < BOARD_WIDTH;
         ++column_index) {
      std::cout << "[ " << board_[(row_index * BOARD_WIDTH) + column_index]
                << " ] ";
    }
    std::cout << '\n';
  }
  std::cout << "------------------------\n";
}
