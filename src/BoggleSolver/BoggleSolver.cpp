#include "BoggleSolver.h"

// system includes
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__SSSE3__)
#include <tmmintrin.h>
#endif

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "Dictionary/CompactTrie.h"
#include "Dictionary/Dictionary.h"
#include "SolveTrace.h"

namespace {
// Tracer for the normal entry points. Every hook in SolveImpl sits behind
// `if constexpr (Tracer::kEnabled)`, so none of them is compiled in.
struct NullTracer {
  static constexpr bool kEnabled = false;
};
} // namespace

BoggleSolver::BoggleSolver(const std::shared_ptr<Dictionary> &dictionary)
    : BoggleSolver(BuildTrie(dictionary)) {}

BoggleSolver::BoggleSolver(std::shared_ptr<const CompactTrie> trie)
    : trie_(std::move(trie)) {
  if (trie_) {
    constexpr size_t BITS_PER_BLOCK = 64;
    found_word_bits_.resize(
        (trie_->GetTotalNodes() + BITS_PER_BLOCK - 1) / BITS_PER_BLOCK, 0);
    // Most boards produce under 200 candidate word hits; start with small
    // L1-friendly buffers rather than allocating per-dictionary-size arrays.
    // All of them grow on demand during a solve.
    found_word_nodes_.resize(1024);
    current_level_paths_.resize(256);
    next_level_paths_.resize(256 * NEIGHBOUR_CELLS + 2);
    paths_to_extend_.resize(256);
  }
}

std::shared_ptr<const CompactTrie>
BoggleSolver::BuildTrie(const std::shared_ptr<Dictionary> &dictionary) {
  if (!dictionary) {
    return nullptr;
  }
  return std::make_shared<const CompactTrie>(*dictionary, MIN_WORD_LENGTH);
}

std::vector<std::string>
BoggleSolver::Solve(const std::array<char, BOARD_SIZE> &board) {
  std::vector<std::string> found_words;
  NullTracer no_tracing;
  SolveImpl(board, found_words, no_tracing);
  return found_words;
}

void BoggleSolver::SolveInto(const std::array<char, BOARD_SIZE> &board,
                             std::vector<std::string_view> &found_words) {
  NullTracer no_tracing;
  SolveImpl(board, found_words, no_tracing);
}

void BoggleSolver::SolveTraced(const std::array<char, BOARD_SIZE> &board,
                               std::vector<std::string_view> &found_words,
                               SolveTrace &trace) {
  SolveImpl(board, found_words, trace);
}

namespace {
// std::countr_zero of an empty 32-bit mask. Tables indexed by a cell found
// with countr_zero have one extra zero entry here, so an unused slot reads a
// harmless 0 instead of needing a branch.
constexpr uint32_t COUNTR_ZERO_OF_EMPTY_MASK = 32;
constexpr size_t PADDED_CELL_TABLE_SIZE = COUNTR_ZERO_OF_EMPTY_MASK + 1;

// Number of (start cell, adjacent cell) pairs on a 4x4 board: the most
// 2-cell paths that seeding can write.
constexpr size_t BOARD_DIRECTED_EDGE_COUNT = 84;

// Precomputed 16-bit neighbour masks without the upper neighbor-count bits.
constexpr std::array<uint32_t, BOARD_SIZE> NEIGHBOUR_MASKS = [] {
  std::array<uint32_t, BOARD_SIZE> neighbour_mask_by_cell{};
  for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
    neighbour_mask_by_cell[cell] = BoggleSolver::ADJACENT_CELLS[cell] & INDEX_MASK;
  }
  return neighbour_mask_by_cell;
}();

// Precomputed upper 32 bits of a PackedPath whose last cell is `cell`:
//   bits 32..47 = neighbour mask of cell, bits 48..63 = (1U << cell).
// OR-ing an entry into a path moves the path onto that cell. Entry 32 is zero
// so std::countr_zero(0) == 32 indexes it safely.
constexpr std::array<uint64_t, PADDED_CELL_TABLE_SIZE> PATH_UPPER_BITS_FOR_CELL =
    [] {
      std::array<uint64_t, PADDED_CELL_TABLE_SIZE> upper_bits_by_cell{};
      for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
        upper_bits_by_cell[cell] = (uint64_t{NEIGHBOUR_MASKS[cell]} << 32) |
                                   (uint64_t{1U << cell} << 48);
      }
      return upper_bits_by_cell;
    }();

// Unpacks a CompactTrie word span: (offset into the word text << 8) | length
std::string_view WordFromSpan(const char *word_text, uint32_t packed_word_span) {
  const uint32_t word_offset = packed_word_span >> 8;
  const uint32_t word_length = packed_word_span & 0xFFU;
  return std::string_view(word_text + word_offset, word_length);
}

// Pure random-access iterator that decodes packed word spans on dereference,
// letting std::vector<std::string_view>::assign size the buffer once and write
// every view directly without zero-initializing or per-element capacity checks.
struct WordViewIterator {
  using iterator_category = std::random_access_iterator_tag;
  using value_type = std::string_view;
  using difference_type = std::ptrdiff_t;
  using pointer = const std::string_view *;
  using reference = std::string_view;

  // Position in the list of trie nodes whose words are being emitted
  const uint32_t *current_word_node;
  const uint32_t *word_spans; // CompactTrie::GetWordSpansData()
  const char *word_text;      // CompactTrie::GetWordTextData()

  std::string_view operator*() const {
    return WordFromSpan(word_text, word_spans[*current_word_node]);
  }
  std::string_view operator[](difference_type offset) const {
    return WordFromSpan(word_text, word_spans[current_word_node[offset]]);
  }
  WordViewIterator &operator++() {
    ++current_word_node;
    return *this;
  }
  WordViewIterator operator++(int) {
    auto position_before_increment = *this;
    ++current_word_node;
    return position_before_increment;
  }
  WordViewIterator &operator--() {
    --current_word_node;
    return *this;
  }
  WordViewIterator &operator+=(difference_type offset) {
    current_word_node += offset;
    return *this;
  }
  WordViewIterator operator+(difference_type offset) const {
    return {current_word_node + offset, word_spans, word_text};
  }
  difference_type operator-(const WordViewIterator &other) const {
    return current_word_node - other.current_word_node;
  }
  bool operator==(const WordViewIterator &other) const {
    return current_word_node == other.current_word_node;
  }
  bool operator!=(const WordViewIterator &other) const {
    return current_word_node != other.current_word_node;
  }
  bool operator<(const WordViewIterator &other) const {
    return current_word_node < other.current_word_node;
  }
};

#if defined(__SSSE3__)
constexpr bool SIMD_LETTER_FILTER_ENABLED = true;
#else
constexpr bool SIMD_LETTER_FILTER_ENABLED = false;
#endif

// Describes the solver's reusable buffers to a SolveTrace
template <typename PathBuffer, typename ActiveBuffer, typename NodeBuffer,
          typename BitBuffer>
SolveTrace::SolverBuffers
DescribeBuffersForTrace(const PathBuffer &current_level_paths,
                        const PathBuffer &next_level_paths,
                        const ActiveBuffer &paths_to_extend,
                        const NodeBuffer &word_hit_nodes,
                        const BitBuffer &found_word_bits) {
  auto describe = [](const auto &buffer) {
    return SolveTrace::Buffer{buffer.data(), buffer.size() * sizeof(buffer[0])};
  };
  return {describe(current_level_paths), describe(next_level_paths),
          describe(paths_to_extend), describe(word_hit_nodes),
          describe(found_word_bits)};
}
} // namespace

template <typename WordType, typename Tracer>
void BoggleSolver::SolveImpl(const std::array<char, BOARD_SIZE> &board,
                             std::vector<WordType> &found_words,
                             [[maybe_unused]] Tracer &tracer) {
  static_assert(!Tracer::kEnabled || std::is_same_v<WordType, std::string_view>,
                "Only the string_view search records the emit stage");
  found_words.clear();
  if (!trie_) [[unlikely]] {
    return;
  }
  const CompactTrie &trie = *trie_;
  const CompactTrie::Node *__restrict trie_nodes = trie.GetNodesData();

  // For each cell, a bitmask of the letters alphabetically before its letter.
  // Counting a node's children among them gives the cell's child in that node.
  // Entry 32 is zero so std::countr_zero(0) == 32 can index it safely when a
  // slot is unused.
  alignas(32) uint32_t letters_before_cell_letter[PADDED_CELL_TABLE_SIZE];
  // For each cell, its letter as 0..25, or INVALID_LETTER for a non-letter
  alignas(16) uint8_t letter_index_by_cell[BOARD_SIZE];

#if defined(__SSSE3__)
  static_assert(BOARD_SIZE == 16, "SIMD letter filtering requires 16 cells");

  // Build the 16-byte SIMD shuffle and bit masks directly in XMM registers.
  // ASCII upper and lower case letters differ only in bit 5; clearing it places
  // valid letters in 0..25 after subtracting 'A'. Unsigned saturating add with
  // (128 - 26) sets bit 7 (0x80) if and only if a byte is >= 26, which causes
  // _mm_shuffle_epi8 to zero the bit selector for any non-letter cell.
  const __m128i board_bytes =
      _mm_loadu_si128(reinterpret_cast<const __m128i *>(board.data()));
  const __m128i cell_letter_indices = _mm_sub_epi8(
      _mm_and_si128(board_bytes, _mm_set1_epi8(static_cast<char>(~0x20))),
      _mm_set1_epi8('A'));
  const __m128i high_bit_set_if_not_letter = _mm_adds_epu8(
      cell_letter_indices, _mm_set1_epi8(static_cast<char>(128 - 26)));
  // Which byte (0..3) of a 32-bit node mask holds each cell's letter bit
  const __m128i mask_byte_for_cell =
      _mm_and_si128(_mm_srli_epi16(cell_letter_indices, 3), _mm_set1_epi8(3));
  // Lookup table turning a bit position 0..7 into that single bit
  const __m128i single_bit_for_position =
      _mm_setr_epi8(1, 2, 4, 8, 16, 32, 64, -128, 1, 2, 4, 8, 16, 32, 64, -128);
  const __m128i bit_position_in_mask_byte = _mm_or_si128(
      _mm_and_si128(cell_letter_indices, _mm_set1_epi8(7)),
      _mm_and_si128(high_bit_set_if_not_letter, _mm_set1_epi8(-128)));
  // For each cell, the bit of its letter within its mask byte (0 if invalid)
  const __m128i cell_letter_bit_in_mask_byte =
      _mm_shuffle_epi8(single_bit_for_position, bit_position_in_mask_byte);
  const __m128i nonzero_to_high_bit_bias = _mm_set1_epi8(127);

  // Clamp any non-letter byte (>= 26) to INVALID_LETTER (26) for the 2-letter
  // lookup table and lower-letter masks.
  const __m128i clamped_letter_indices = _mm_min_epu8(
      cell_letter_indices,
      _mm_set1_epi8(static_cast<char>(CompactTrie::INVALID_LETTER)));
  _mm_store_si128(reinterpret_cast<__m128i *>(letter_index_by_cell),
                  clamped_letter_indices);
  for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
    letters_before_cell_letter[cell] = (1U << letter_index_by_cell[cell]) - 1U;
  }
  letters_before_cell_letter[COUNTR_ZERO_OF_EMPTY_MASK] = 0;

  // Project all outgoing trie letters onto the board's 16 cells at once.
  // Each byte of cell_has_child_bit is either 0 or a single power-of-two bit
  // (1..128); adding 127 sets bit 7 iff that byte is non-zero, so movemask
  // directly yields the positive 16-bit cell mask without cmpeq or invert.
  auto cells_whose_letter_has_child = [&](uint32_t trie_node_mask) -> uint32_t {
    const __m128i node_mask_in_every_lane =
        _mm_set1_epi32(static_cast<int32_t>(trie_node_mask));
    const __m128i cell_has_child_bit = _mm_and_si128(
        _mm_shuffle_epi8(node_mask_in_every_lane, mask_byte_for_cell),
        cell_letter_bit_in_mask_byte);
    return static_cast<uint32_t>(_mm_movemask_epi8(
        _mm_add_epi8(cell_has_child_bit, nonzero_to_high_bit_bias)));
  };
#else
  // For each letter, a bitmask of the cells showing it
  std::array<uint16_t, Dictionary::ALPHABET_SIZE> cells_by_letter{};
  // Bitmask of the letters that appear anywhere on the board
  uint32_t letters_on_board = 0;
  for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
    const uint32_t letter_index =
        (static_cast<unsigned char>(board[cell]) & ~0x20U) - 'A';
    if (letter_index < Dictionary::ALPHABET_SIZE) {
      letter_index_by_cell[cell] = static_cast<uint8_t>(letter_index);
      letters_before_cell_letter[cell] = (1U << letter_index) - 1U;
      cells_by_letter[letter_index] |= static_cast<uint16_t>(1U << cell);
      letters_on_board |= (1U << letter_index);
    } else {
      letter_index_by_cell[cell] =
          static_cast<uint8_t>(CompactTrie::INVALID_LETTER);
      letters_before_cell_letter[cell] = 0;
    }
  }
  letters_before_cell_letter[COUNTR_ZERO_OF_EMPTY_MASK] = 0;

  auto cells_whose_letter_has_child = [&](uint32_t trie_node_mask) -> uint32_t {
    uint32_t matching_cells = 0;
    for (uint32_t letters_to_check = trie_node_mask & letters_on_board;
         letters_to_check != 0; letters_to_check &= letters_to_check - 1) {
      matching_cells |= cells_by_letter[static_cast<uint32_t>(
          std::countr_zero(letters_to_check))];
    }
    return matching_cells;
  };
#endif

  if constexpr (Tracer::kEnabled) {
    tracer.BeginSolve(board, trie,
                      {letter_index_by_cell, letters_before_cell_letter,
                       NEIGHBOUR_MASKS.data(), PATH_UPPER_BITS_FOR_CELL.data(),
                       SIMD_LETTER_FILTER_ENABLED},
                      DescribeBuffersForTrace(
                          current_level_paths_, next_level_paths_,
                          paths_to_extend_, found_word_nodes_,
                          found_word_bits_));
  }

  // Seed the BFS queue directly at depth 2 using the precomputed 1,728-byte
  // 2-letter lookup table, bypassing Level 0 and Level 1 completely (no
  // depth-1 SIMD filtering, no Level-1 queue writes/reads, and zero keep>=3
  // branches). Fall back to depth 1 only if a custom trie marks 1-cell words.
  // Seeding writes one slot past the last kept path, hence the + 1.
  if (current_level_paths_.size() < BOARD_DIRECTED_EDGE_COUNT + 1)
      [[unlikely]] {
    current_level_paths_.resize(256);
  }
  size_t current_level_path_count = 0;
  if (!trie.HasDepth1Words()) [[likely]] {
    PackedPath *__restrict path_write_cursor = current_level_paths_.data();
    const auto *__restrict depth2_node_table = trie.GetPairNodeTable();
    for (uint32_t first_cell = 0; first_cell < BOARD_SIZE; ++first_cell) {
      const uint16_t *__restrict depth2_nodes_after_first_letter =
          depth2_node_table[letter_index_by_cell[first_cell]].data();
      uint32_t unvisited_neighbours = NEIGHBOUR_MASKS[first_cell];
      const uint64_t first_cell_visited_bit = uint64_t{1U << first_cell} << 48;
      do {
        const auto second_cell =
            static_cast<uint32_t>(std::countr_zero(unvisited_neighbours));
        unvisited_neighbours &= unvisited_neighbours - 1;
        const uint32_t depth2_node =
            depth2_nodes_after_first_letter[letter_index_by_cell[second_cell]];
        // Written unconditionally; the cursor only advances (keeping the
        // path) when the two letters can lead to a word.
        *path_write_cursor = uint64_t{depth2_node} | first_cell_visited_bit |
                             PATH_UPPER_BITS_FOR_CELL[second_cell];
        if constexpr (Tracer::kEnabled) {
          tracer.SeedEdge(
              first_cell, second_cell,
              &depth2_nodes_after_first_letter[letter_index_by_cell[second_cell]],
              path_write_cursor);
        }
        path_write_cursor += (depth2_node != 0);
      } while (unvisited_neighbours != 0);
    }
    current_level_path_count =
        static_cast<size_t>(path_write_cursor - current_level_paths_.data());
  } else {
    // Only reached with a custom trie; this seeding is not traced

    const uint32_t root_mask = trie_nodes[CompactTrie::GetRootIndex()].mask;
    const uint32_t root_first_child =
        trie_nodes[CompactTrie::GetRootIndex()].first_child;
    PackedPath *__restrict paths = current_level_paths_.data();
    for (uint32_t start_cells = cells_whose_letter_has_child(root_mask);
         start_cells != 0; start_cells &= start_cells - 1) {
      const auto start_cell =
          static_cast<uint32_t>(std::countr_zero(start_cells));
      const uint32_t depth1_node =
          root_first_child +
          std::popcount(root_mask & letters_before_cell_letter[start_cell]);
      paths[current_level_path_count++] =
          uint64_t{depth1_node} | PATH_UPPER_BITS_FOR_CELL[start_cell];
    }
  }

  // Trie nodes of every word-ending path seen, duplicates included
  uint32_t *__restrict word_hit_write_cursor = found_word_nodes_.data();

  while (current_level_path_count > 0) {
    if (next_level_paths_.size() <
        current_level_path_count * NEIGHBOUR_CELLS + 2) [[unlikely]] {
      next_level_paths_.resize(current_level_path_count * NEIGHBOUR_CELLS + 2);
    }
    if (paths_to_extend_.size() <= current_level_path_count) [[unlikely]] {
      paths_to_extend_.resize(current_level_path_count + 1);
    }
    const auto word_hits_so_far = static_cast<size_t>(
        word_hit_write_cursor - found_word_nodes_.data());
    if (word_hits_so_far + current_level_path_count >=
        found_word_nodes_.size()) [[unlikely]] {
      found_word_nodes_.resize(
          std::max(found_word_nodes_.size() * 2,
                   word_hits_so_far + current_level_path_count + 1));
      word_hit_write_cursor = found_word_nodes_.data() + word_hits_so_far;
    }
    if constexpr (Tracer::kEnabled) {
      tracer.BeginLevel(current_level_path_count,
                        DescribeBuffersForTrace(
                            current_level_paths_, next_level_paths_,
                            paths_to_extend_, found_word_nodes_,
                            found_word_bits_));
    }

    // Phase A (Filter): load each trie node once, record candidate word
    // hits branchlessly without touching found_word_bits_ (deferred
    // deduplication), compute matching unused neighbours, and drop dead
    // ends (~54% of paths) before any tzcnt, popcnt, or child PathState
    // packing runs.
    const PackedPath *__restrict path_read_cursor = current_level_paths_.data();
    const PackedPath *const current_level_end =
        path_read_cursor + current_level_path_count;
    ActiveState *__restrict extendable_write_cursor = paths_to_extend_.data();

    for (; path_read_cursor != current_level_end; ++path_read_cursor) {
      const PackedPath packed_path = *path_read_cursor;
      const uint32_t trie_node_index = static_cast<uint32_t>(packed_path);
      const uint32_t last_cell_neighbours =
          static_cast<uint32_t>((packed_path >> 32) & INDEX_MASK);
      const uint32_t visited_cells = static_cast<uint32_t>(packed_path >> 48);

      const CompactTrie::Node trie_node = trie_nodes[trie_node_index];
      const uint32_t trie_node_mask = trie_node.mask;
      // 1 if the node ends a word (CompactTrie::END_OF_WORD_BIT is bit 31)
      const uint32_t node_is_word = trie_node_mask >> 31;

      // Record any word hit unconditionally; duplicates are filtered
      // after BFS so the inner loop never touches the 53 KB
      // found_word_bits_ array.
      *word_hit_write_cursor = trie_node_index;
      word_hit_write_cursor += node_is_word;

      const uint32_t cells_to_extend_into =
          last_cell_neighbours & ~visited_cells &
          cells_whose_letter_has_child(trie_node_mask);
      *extendable_write_cursor = {trie_node_mask, trie_node.first_child,
                                  visited_cells, cells_to_extend_into};
      if constexpr (Tracer::kEnabled) {
        tracer.FilterPath(path_read_cursor, &trie_nodes[trie_node_index],
                          word_hit_write_cursor - node_is_word,
                          extendable_write_cursor,
                          cells_whose_letter_has_child(trie_node_mask));
      }
      extendable_write_cursor += (cells_to_extend_into != 0);
    }

    // Phase B (Expand): multi-pass branchless 2-slot compaction over
    // surviving active paths. Every active entry has cells_to_extend_into
    // != 0, emits 1 or 2 packed 64-bit PathStates, and compacts entries with
    // remaining bits in place. This eliminates all data-dependent branch
    // mispredictions across levels.
    PackedPath *__restrict next_level_write_cursor = next_level_paths_.data();
    ActiveState *__restrict extendable_begin = paths_to_extend_.data();
    ActiveState *extendable_end = extendable_write_cursor;

    while (extendable_end != extendable_begin) {
      if constexpr (Tracer::kEnabled) {
        tracer.BeginExpandPass(
            static_cast<size_t>(extendable_end - extendable_begin));
      }
      ActiveState *__restrict still_extendable_write_cursor = extendable_begin;
      for (const ActiveState *__restrict entry_cursor = extendable_begin;
           entry_cursor != extendable_end; ++entry_cursor) {
        const ActiveState entry = *entry_cursor;

        // Always take the lowest remaining cell, and the next one if any.
        // When only one is left, the second write lands in a spare slot
        // that the cursor does not keep.
        const auto first_new_cell =
            static_cast<uint32_t>(std::countr_zero(entry.cells_to_extend_into));
        const uint32_t cells_after_first =
            entry.cells_to_extend_into & (entry.cells_to_extend_into - 1);
        const uint32_t first_new_child =
            entry.first_child_index +
            std::popcount(entry.trie_node_mask &
                          letters_before_cell_letter[first_new_cell]);

        const auto second_new_cell =
            static_cast<uint32_t>(std::countr_zero(cells_after_first));
        const uint32_t cells_left_for_next_pass =
            cells_after_first & (cells_after_first - 1);
        const uint32_t second_new_child =
            entry.first_child_index +
            std::popcount(entry.trie_node_mask &
                          letters_before_cell_letter[second_new_cell]);

        const uint64_t visited_cells_upper_bits =
            uint64_t{entry.visited_cells} << 48;
        next_level_write_cursor[0] = uint64_t{first_new_child} |
                                     visited_cells_upper_bits |
                                     PATH_UPPER_BITS_FOR_CELL[first_new_cell];
        next_level_write_cursor[1] = uint64_t{second_new_child} |
                                     visited_cells_upper_bits |
                                     PATH_UPPER_BITS_FOR_CELL[second_new_cell];
        const uint32_t has_second_cell = cells_after_first != 0;
        next_level_write_cursor += 1 + has_second_cell;

        *still_extendable_write_cursor = {
            entry.trie_node_mask, entry.first_child_index, entry.visited_cells,
            cells_left_for_next_pass};
        if constexpr (Tracer::kEnabled) {
          tracer.ExpandEntry(entry_cursor, &entry,
                             next_level_write_cursor - 1 - has_second_cell,
                             still_extendable_write_cursor);
        }
        still_extendable_write_cursor += (cells_left_for_next_pass != 0);
      }
      extendable_end = still_extendable_write_cursor;
    }

    current_level_path_count = static_cast<size_t>(next_level_write_cursor -
                                                   next_level_paths_.data());
    std::swap(current_level_paths_, next_level_paths_);
  }

  // Deduplicate the candidate word hits after the search, preserving
  // first-seen order, then emit word text and clear only the touched
  // 64-bit bitset blocks.
  uint32_t *__restrict word_hit_nodes = found_word_nodes_.data();
  const auto word_hit_count =
      static_cast<size_t>(word_hit_write_cursor - word_hit_nodes);
  if (word_hit_count == 0) [[unlikely]] {
    return;
  }

  // Unique word nodes are compacted to the front of word_hit_nodes in place
  uint64_t *__restrict found_word_bits = found_word_bits_.data();
  size_t unique_word_count = 0;
  for (size_t hit_index = 0; hit_index < word_hit_count; ++hit_index) {
    const uint32_t word_node = word_hit_nodes[hit_index];
    uint64_t &found_bits_block = found_word_bits[word_node >> 6];
    const uint64_t word_node_bit = uint64_t{1} << (word_node & 63);
    const uint64_t is_first_sighting = (found_bits_block & word_node_bit) == 0;
    found_bits_block |= word_node_bit;
    word_hit_nodes[unique_word_count] = word_node;
    if constexpr (Tracer::kEnabled) {
      tracer.DedupCandidate(&word_hit_nodes[hit_index], &found_bits_block,
                            &word_hit_nodes[unique_word_count],
                            is_first_sighting != 0);
    }
    unique_word_count += is_first_sighting;
  }

  const uint32_t *__restrict word_spans = trie.GetWordSpansData();
  const char *__restrict word_text = trie.GetWordTextData();

  if constexpr (std::is_same_v<WordType, std::string_view>) {
    found_words.assign(
        WordViewIterator{word_hit_nodes, word_spans, word_text},
        WordViewIterator{word_hit_nodes + unique_word_count, word_spans,
                         word_text});
    for (size_t unique_index = 0; unique_index < unique_word_count;
         ++unique_index) {
      found_word_bits[word_hit_nodes[unique_index] >> 6] = 0;
    }
    if constexpr (Tracer::kEnabled) {
      tracer.EmitWords(word_hit_nodes, unique_word_count, word_spans,
                       found_words.data());
      tracer.ClearFoundBits(word_hit_nodes, unique_word_count, found_word_bits);
    }
  } else {
    found_words.reserve(unique_word_count);
    for (size_t unique_index = 0; unique_index < unique_word_count;
         ++unique_index) {
      const uint32_t word_node = word_hit_nodes[unique_index];
      found_words.emplace_back(WordFromSpan(word_text, word_spans[word_node]));
      found_word_bits[word_node >> 6] = 0;
    }
  }
}
