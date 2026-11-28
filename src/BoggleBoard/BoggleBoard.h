#ifndef BOGGLE_BOARD_H
#define BOGGLE_BOARD_H

// system includes
#include <array>
#include <bit>
#include <cstdint>
#include <string_view>

// global board variables
constexpr static const uint32_t BOARD_WIDTH = 4;
constexpr static const uint32_t BOARD_HEIGHT = 4;
constexpr static const uint32_t TOTAL_DICE = 16;
constexpr static const uint32_t DICE_FACES = 6;
constexpr static const uint32_t NEIGHBOUR_CELLS = 8;
constexpr static const uint32_t BOARD_SIZE = BOARD_WIDTH * BOARD_HEIGHT;
constexpr static const uint32_t MAX_WORD_LENGTH = 17;

/// @brief Represents a 4x4 Boggle board
/// @details Handles the shuffling and generation of a random board
class BoggleBoard {
public:
  /// @brief Default constructor. Seeds the generator from std::random_device
  /// and shuffles the board
  BoggleBoard();

  /// @brief Constructs a board with a fixed seed, giving a reproducible
  /// sequence of boards (useful for benchmarks and tests)
  /// @param random_seed seed for the random number generator
  explicit BoggleBoard(uint32_t random_seed);

  /// @brief Default destructor for BoggleBoard
  ~BoggleBoard() = default;

  // Delete copy constructor and copy assignment operator
  BoggleBoard(const BoggleBoard &) = delete;
  BoggleBoard &operator=(const BoggleBoard &) = delete;

  // Delete move constructor and move assignment operator
  BoggleBoard(BoggleBoard &&) = delete;
  BoggleBoard &operator=(BoggleBoard &&) = delete;

  /// @brief Shuffles the dice and their faces to generate a new random board
  /// @details Fully unrolled in-place Fisher-Yates shuffle and die-face roll
  /// consuming four inline 64-bit Xoshiro256++ outputs (32 random bytes: 15
  /// swaps and 16 face rolls) with zero divisions and zero out-of-line calls.
  inline void Shuffle() {
    // One step of the Fisher-Yates shuffle: pick a random die from positions
    // 0..board_position, swap it into board_position, then roll it.
    // Each random byte is scaled into range with a multiply-and-shift
    // ((byte * range) >> 8) instead of a slower modulo.
    auto place_random_die_at = [&]<uint32_t board_position>(
                                   uint64_t random_bits_for_swap,
                                   uint64_t random_bits_for_face) {
      const uint32_t random_swap_position =
          ((static_cast<uint32_t>(random_bits_for_swap) & 0xFFU) *
           (board_position + 1U)) >>
          8;
      const uint8_t chosen_die = dice_order_[random_swap_position];
      dice_order_[random_swap_position] = dice_order_[board_position];
      dice_order_[board_position] = chosen_die;
      const uint32_t rolled_face =
          ((static_cast<uint32_t>(random_bits_for_face) & 0xFFU) *
           DICE_FACES) >>
          8;
      board_[board_position] = STANDARD_DICE[chosen_die][rolled_face];
    };

    // 32 random bytes, one byte per decision. The "high" words drive board
    // positions 15..8 and the "low" words positions 7..0, lowest byte first.
    // The order of these calls fixes the board produced by a given seed.
    const uint64_t swaps_high = NextRandom64(); // swap bytes, positions 15..8
    const uint64_t swaps_low = NextRandom64();  // swap bytes, positions 7..1
    const uint64_t faces_high = NextRandom64(); // face bytes, positions 15..8
    const uint64_t faces_low = NextRandom64();  // face bytes, positions 7..0

    place_random_die_at.template operator()<15>(swaps_high, faces_high);
    place_random_die_at.template operator()<14>(swaps_high >> 8, faces_high >> 8);
    place_random_die_at.template operator()<13>(swaps_high >> 16, faces_high >> 16);
    place_random_die_at.template operator()<12>(swaps_high >> 24, faces_high >> 24);
    place_random_die_at.template operator()<11>(swaps_high >> 32, faces_high >> 32);
    place_random_die_at.template operator()<10>(swaps_high >> 40, faces_high >> 40);
    place_random_die_at.template operator()<9>(swaps_high >> 48, faces_high >> 48);
    place_random_die_at.template operator()<8>(swaps_high >> 56, faces_high >> 56);

    place_random_die_at.template operator()<7>(swaps_low, faces_low);
    place_random_die_at.template operator()<6>(swaps_low >> 8, faces_low >> 8);
    place_random_die_at.template operator()<5>(swaps_low >> 16, faces_low >> 16);
    place_random_die_at.template operator()<4>(swaps_low >> 24, faces_low >> 24);
    place_random_die_at.template operator()<3>(swaps_low >> 32, faces_low >> 32);
    place_random_die_at.template operator()<2>(swaps_low >> 40, faces_low >> 40);
    place_random_die_at.template operator()<1>(swaps_low >> 48, faces_low >> 48);

    // Position 0 has nothing left to swap with; only its face is rolled.
    const uint32_t rolled_face_for_position_0 =
        ((static_cast<uint32_t>(faces_low >> 56) & 0xFFU) * DICE_FACES) >> 8;
    board_[0] = STANDARD_DICE[dice_order_[0]][rolled_face_for_position_0];
  }

  /// @brief Gets the character at the given row and column
  /// @param row_index row index, 0 at the top
  /// @param column_index column index, 0 at the left
  /// @return character at the specified location, or '\0' if out of bounds
  char GetCharAtIndex(uint32_t row_index, uint32_t column_index) const;

  /// @brief Returns the 2D boggle board
  /// @return 4x4 array of characters representing the board
  std::array<std::array<char, BOARD_WIDTH>, BOARD_HEIGHT> GetBoard() const {
  return std::bit_cast<std::array<std::array<char, BOARD_WIDTH>, BOARD_HEIGHT>>(
      board_);
}

/// @brief Returns the boggle board in a flattened 1D array
/// @return array of 16 characters representing the board
std::array<char, BOARD_SIZE> GetFlattenedBoard() const { return board_; }

/// @brief Print an ASCII representation of the board to standard output
void PrintBoard() const;

private:
// Inline Xoshiro256++ (Blackman & Vigna): 32-byte state (vs 5,000 bytes for
// std::mt19937), period 2^256 - 1, passes BigCrush/PractRand, and inlines
// directly into Shuffle() with zero out-of-line function calls.
inline uint64_t NextRandom64() {
  const uint64_t random_output =
      std::rotl(rng_state_[0] + rng_state_[3], 23) + rng_state_[0];
  const uint64_t shifted_state_word_1 = rng_state_[1] << 17;
  rng_state_[2] ^= rng_state_[0];
  rng_state_[3] ^= rng_state_[1];
  rng_state_[1] ^= rng_state_[2];
  rng_state_[0] ^= rng_state_[3];
  rng_state_[2] ^= shifted_state_word_1;
  rng_state_[3] = std::rotl(rng_state_[3], 45);
  return random_output;
}

// Stored as a flat 2D table (aligned to 8 bytes per die) rather than
// string_views to avoid pointer indirection on every die face lookup.
static constexpr std::array<std::array<char, 8>, TOTAL_DICE> STANDARD_DICE = {{
    {'A', 'W', 'O', 'T', 'O', 'T', 0, 0},
    {'B', 'O', 'A', 'J', 'B', 'O', 0, 0},
    {'H', 'N', 'Z', 'N', 'H', 'L', 0, 0},
    {'I', 'S', 'T', 'O', 'E', 'S', 0, 0},
    {'T', 'S', 'D', 'I', 'Y', 'T', 0, 0},
    {'P', 'S', 'C', 'A', 'O', 'H', 0, 0},
    {'T', 'Y', 'T', 'L', 'R', 'E', 0, 0},
    {'E', 'R', 'X', 'I', 'D', 'L', 0, 0},
    {'F', 'S', 'A', 'F', 'P', 'K', 0, 0},
    {'Q', 'U', 'I', 'H', 'N', 'M', 0, 0},
    {'S', 'N', 'E', 'I', 'U', 'E', 0, 0},
    {'A', 'E', 'A', 'N', 'G', 'E', 0, 0},
    {'R', 'V', 'T', 'W', 'E', 'H', 0, 0},
    {'T', 'M', 'U', 'O', 'I', 'C', 0, 0},
    {'W', 'E', 'E', 'N', 'G', 'H', 0, 0},
    {'L', 'Y', 'V', 'R', 'D', 'E', 0, 0},
}};

// 32-byte Xoshiro256++ PRNG state seeded once via SplitMix64 on construction.
std::array<uint64_t, 4> rng_state_{};

// Order in which the dice are placed on the board, shuffled in place.
std::array<uint8_t, TOTAL_DICE> dice_order_{};

// Stored flat so Shuffle() writes directly to board_[i] without row/col math
// and GetFlattenedBoard() returns the 16-byte register value directly.
alignas(16) std::array<char, BOARD_SIZE> board_{};
}
;

#endif // BOGGLE_BOARD_H
