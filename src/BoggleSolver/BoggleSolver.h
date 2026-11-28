#ifndef BOGGLE_SOLVER_H
#define BOGGLE_SOLVER_H

// system includes
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "Dictionary/CompactTrie.h"
#include "Dictionary/Dictionary.h"

class SolveTrace;

// Words shorter than this do not score in Boggle
constexpr uint32_t MIN_WORD_LENGTH = 3;

// Layout of each packed ADJACENT_CELLS entry:
//   bits  0..15: bitmask of the neighbouring cells (bit i = cell i)
//   bits 16..19: number of neighbouring cells
constexpr uint32_t COUNT_SHIFT = 16;
constexpr uint32_t COUNT_MASK = 0xF;    // 4 bits (1111 in binary)
constexpr uint32_t INDEX_MASK = 0xFFFF; // 16 bits (all 1s)

/// @brief Helper method to precompute neighbour cells
/// @return For each cell, its packed neighbour count and neighbour bitmask
static constexpr std::array<uint32_t, BOARD_SIZE> CalculateNeighbours() {
  std::array<uint32_t, BOARD_SIZE> packed_neighbours_by_cell{};

  // Column and row offsets of the 8 surrounding cells, paired by position
  constexpr int32_t column_offsets[NEIGHBOUR_CELLS]{-1, 0, 1, -1, 1, -1, 0, 1};
  constexpr int32_t row_offsets[NEIGHBOUR_CELLS]{-1, -1, -1, 0, 0, 1, 1, 1};

  for (uint32_t cell_index = 0; cell_index < BOARD_SIZE; ++cell_index) {
    const auto cell_column = static_cast<int32_t>(cell_index % BOARD_WIDTH);
    const auto cell_row = static_cast<int32_t>(cell_index / BOARD_WIDTH);

    uint32_t neighbour_count = 0;
    uint32_t neighbour_bitmask = 0;

    for (uint32_t direction = 0; direction < NEIGHBOUR_CELLS; ++direction) {
      const int32_t neighbour_column = cell_column + column_offsets[direction];
      const int32_t neighbour_row = cell_row + row_offsets[direction];

      const bool neighbour_is_on_board =
          neighbour_column >= 0 &&
          neighbour_column < static_cast<int32_t>(BOARD_WIDTH) &&
          neighbour_row >= 0 &&
          neighbour_row < static_cast<int32_t>(BOARD_HEIGHT);
      if (neighbour_is_on_board) {
        const uint32_t neighbour_index =
            (neighbour_row * BOARD_WIDTH) + neighbour_column;

        // Set the bit corresponding to the neighbour index
        neighbour_bitmask |= (1U << neighbour_index);
        neighbour_count++;
      }
    }
    // Store the count in the upper bits and the bitmask in the lower bits
    packed_neighbours_by_cell[cell_index] =
        (neighbour_count << COUNT_SHIFT) | neighbour_bitmask;
  }
  return packed_neighbours_by_cell;
}

/// @brief Solves a Boggle board for a given dictionary
class BoggleSolver {
public:
  /// @brief Precomputed adjacent cells at compile time, one packed entry per
  /// cell (see COUNT_SHIFT for the layout)
  static constexpr std::array<uint32_t, BOARD_SIZE> ADJACENT_CELLS =
      CalculateNeighbours();

  /// @brief Constructor of the Boggle Solver
  /// @param dictionary Shared pointer to the loaded dictionary. A compact copy
  /// is taken, so words inserted afterwards are not found.
  explicit BoggleSolver(const std::shared_ptr<Dictionary> &dictionary);

  /// @brief Constructs a solver that shares an already built trie. Use this to
  /// run one solver per thread without copying the dictionary for each.
  /// @param trie Trie made by BuildTrie()
  explicit BoggleSolver(std::shared_ptr<const CompactTrie> trie);

  /// @brief Builds the trie used by the solver from a dictionary
  /// @param dictionary The loaded dictionary
  /// @return The trie, or nullptr if dictionary is nullptr
  static std::shared_ptr<const CompactTrie>
  BuildTrie(const std::shared_ptr<Dictionary> &dictionary);

  /// @brief Default destructor
  ~BoggleSolver() = default;

  // Delete copy constructor and copy assignment operator
  BoggleSolver(const BoggleSolver &) = delete;
  BoggleSolver &operator=(const BoggleSolver &) = delete;

  // Delete move constructor and move assignment operator
  BoggleSolver(BoggleSolver &&) = delete;
  BoggleSolver &operator=(BoggleSolver &&) = delete;

  /// @brief Returns owned words of at least 3 letters on the board
  /// @param board Flattened 1D boggle board
  /// @return A vector of words found on the board. Words made from fewer
  /// cells come first; Solve and SolveInto return the same order.
  std::vector<std::string> Solve(const std::array<char, BOARD_SIZE> &board);

  /// @brief Writes word views into a caller-owned buffer, retaining its
  /// capacity
  /// @param board Flattened 1D boggle board
  /// @param found_words Cleared before searching, including with a null trie
  /// @details Views refer to immutable trie text and remain valid while that
  /// CompactTrie is alive, including across later solves. Retain the shared
  /// trie if views must outlive this solver. No word text is copied.
  void SolveInto(const std::array<char, BOARD_SIZE> &board,
                 std::vector<std::string_view> &found_words);

  /// @brief Same as SolveInto, and records every step and memory access
  /// @param board Flattened 1D boggle board
  /// @param found_words Receives the same words as SolveInto
  /// @param trace Cleared, then filled with this solve. Much slower than
  /// SolveInto; intended for the visualiser and tests.
  void SolveTraced(const std::array<char, BOARD_SIZE> &board,
                   std::vector<std::string_view> &found_words,
                   SolveTrace &trace);

  /// @brief Helper method to extract the neighbor count from packed data
  /// @param packed_neighbours One ADJACENT_CELLS entry
  /// @return The number of neighbors
  static constexpr uint32_t GetNeighborCount(uint32_t packed_neighbours) {
    return (packed_neighbours >> COUNT_SHIFT) & COUNT_MASK;
  }

  /// @brief Returns precomputed adjacent cells
  /// @return Reference to the static constexpr array
  static const std::array<uint32_t, BOARD_SIZE> &GetAdjacentCells() {
    return ADJACENT_CELLS;
  }

private:
  // Instantiated in the implementation for strings and string views, so both
  // APIs use the same search without an intermediate result vector. Tracer is
  // SolveTrace for SolveTraced(), or a type whose hooks are compiled out.
  template <typename WordType, typename Tracer>
  void SolveImpl(const std::array<char, BOARD_SIZE> &board,
                 std::vector<WordType> &found_words, Tracer &tracer);

    // A path on the board that spells a prefix in the trie, packed into 64
    // bits:
    //   bits  0..31: trie node index
    //   bits 32..47: neighbours of the last cell (16 bits)
    //   bits 48..63: visited cell bitmask (16 bits)
    // Packing into uint64_t guarantees every candidate write is a single 64-bit
    // store instead of three narrow stores.
    using PackedPath = uint64_t;

    // A path that can still grow, queued between the filter pass (Phase A)
    // and the branchless 2-slot expansion pass (Phase B). Each Phase B pass
    // removes up to two cells from cells_to_extend_into until none remain.
    struct alignas(16) ActiveState {
      // Raw CompactTrie::Node::mask of the path's node (children + word bit)
      uint32_t trie_node_mask;
      // CompactTrie index of that node's first child
      uint32_t first_child_index;
      // 16-bit bitmask of the cells already used by the path
      uint32_t visited_cells;
      // Non-zero 16-bit bitmask of adjacent, unvisited cells whose letter has
      // a child in the trie node: each one extends the path by one cell
      uint32_t cells_to_extend_into;
    };

    // Read-only, so one trie can be shared by solvers on several threads
    std::shared_ptr<const CompactTrie> trie_;

    // Paths of the current length, and the paths one cell longer built from
    // them. Kept between solves so their capacity is reused.
    std::vector<PackedPath> current_level_paths_;
    std::vector<PackedPath> next_level_paths_;

    // Paths that can still grow (cells_to_extend_into != 0), passed from
    // Phase A to Phase B within a level.
    std::vector<ActiveState> paths_to_extend_;

    // One bit per trie node, set during post-search deduplication so each found
    // word is listed once. Only the 64-bit blocks touched by found words are
    // cleared at the end of each solve.
    std::vector<uint64_t> found_word_bits_;

    // Candidate word nodes recorded branchlessly during search (duplicates are
    // filtered out after the search). Grows on demand if a board exceeds 1024
    // word hits.
    std::vector<uint32_t> found_word_nodes_;
  };

#endif // BOGGLE_SOLVER_H
