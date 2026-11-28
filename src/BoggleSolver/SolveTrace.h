#ifndef SOLVE_TRACE_H
#define SOLVE_TRACE_H

// system includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "Dictionary/CompactTrie.h"

/// @brief Records each step and memory access of one solve, for replay in a
/// visualiser
/// @details BoggleSolver::SolveTraced() calls the hooks below from inside the
/// real search loop, so the trace follows the code that is benchmarked. The
/// plain Solve() and SolveInto() use a tracer whose hooks are compiled out.
///
/// Accesses are recorded at source level: one entry per load or store written
/// in BoggleSolver.cpp, using the real addresses. The optimiser may keep some
/// of these values in registers, so the trace can show slightly more traffic
/// than the machine code performs.
class SolveTrace {
public:
  /// @brief Lets BoggleSolver compile the tracing hooks in
  static constexpr bool kEnabled = true;

  /// @brief Region index used when an address is in no known region
  static constexpr uint16_t NO_REGION = 0xFFFF;

  /// @brief What a block of memory is used for
  enum class RegionKind : uint8_t {
    Input,        // the caller's board
    Stack,        // per-solve tables on the solver's stack
    Constant,     // compile-time tables in the solver
    Trie,         // the shared, read-only CompactTrie
    SolverBuffer, // buffers owned by the solver and reused between solves
    Output,       // the caller's result vector
  };

  /// @brief A named block of memory that accesses are attributed to
  struct Region {
    std::string name;
    RegionKind kind = RegionKind::Input;
    uint64_t base = 0;      // address of the first byte
    uint64_t bytes = 0;     // size in bytes
    uint32_t element = 1;   // size of one entry, for display
  };

  /// @brief One stage of the search, at the granularity the visualiser steps
  enum class StepKind : uint8_t {
    PrepareLetters,  // board letters mapped to indices, lower-letter masks
    SeedEdge,        // one board edge looked up in the 2-letter table
    BeginLevel,      // buffers sized for the next level
    FilterPath,      // Phase A: one path of the current level filtered
    BeginExpandPass, // Phase B: start of one compaction pass
    ExpandEntry,     // Phase B: one active entry emits one or two paths
    DedupCandidate,  // one recorded word hit checked against the found bits
    EmitWord,        // one unique word written to the output
    ClearFoundBits,  // one found-bits block reset for the next solve
  };

  /// @brief One load or store
  struct Access {
    uint64_t address = 0;
    std::array<uint64_t, 2> value{}; // bytes stored (writes of <= 16 bytes)
    uint32_t step = 0;               // index into Steps()
    uint32_t offset = 0;             // byte offset inside the region
    uint16_t region = NO_REGION;
    uint8_t size = 0;
    bool write = false;
    bool speculative = false; // branchless store to a slot that is not kept
  };

  /// @brief One step of the search and the state it leaves behind
  struct Step {
    StepKind kind = StepKind::PrepareLetters;
    uint8_t level = 0;   // cells in the paths read by this step
    uint8_t pass = 0;    // Phase B compaction pass
    uint8_t cell0 = 0xFF; // first cell chosen (seed start or expand child 0)
    uint8_t cell1 = 0xFF; // second cell chosen (seed end or expand child 1)
    uint8_t emitted = 0; // paths or words written by this step
    bool kept = false;   // path survives, or the word is new
    bool is_word = false;
    uint16_t visited = 0;
    uint16_t neighbours = 0;
    uint16_t matching = 0; // cells whose letter has a child in the node
    uint16_t keep = 0;     // matching, adjacent and unvisited cells left
    uint32_t index = 0;    // position in the loop of this phase
    uint32_t write_index = 0;
    uint32_t node = 0;     // trie node read (or produced, for seeds)
    uint32_t mask = 0;
    uint32_t first_child = 0;
    uint32_t child0 = 0;
    uint32_t child1 = 0;
    uint32_t first_access = 0;
    uint32_t access_count = 0;
    // Queue fill counts after this step
    uint32_t level_size = 0;
    uint32_t active_size = 0;
    uint32_t next_size = 0;
    uint32_t found_size = 0;
    uint32_t unique_size = 0;
    // Regions holding the current and next level (they swap every level)
    uint16_t level_region = NO_REGION;
    uint16_t next_region = NO_REGION;
  };

  /// @brief A solver-owned buffer handed to the tracer
  struct Buffer {
    const void *data = nullptr;
    size_t bytes = 0;
  };

  /// @brief The solver buffers, named after the BoggleSolver members
  struct SolverBuffers {
    Buffer current_level_paths; // paths of the level being filtered
    Buffer next_level_paths;    // paths one cell longer, being written
    Buffer paths_to_extend;     // Phase A survivors expanded by Phase B
    Buffer found_word_nodes;    // trie node of every word hit
    Buffer found_word_bits;     // one bit per trie node, for deduplication
  };

  /// @brief The per-solve and constant lookup tables of the solver
  struct SolverTables {
    // Letter of each cell as 0..25, or INVALID_LETTER. 16 entries
    const uint8_t *letter_index_by_cell = nullptr;
    // Bitmask of the letters before each cell's letter. 33 entries
    const uint32_t *letters_before_cell_letter = nullptr;
    // Bitmask of the neighbours of each cell. 16 entries
    const uint32_t *neighbour_masks = nullptr;
    // Upper 32 bits of a packed path ending on each cell. 33 entries
    const uint64_t *path_upper_bits_for_cell = nullptr;
    // True if the SSSE3 filter was compiled in
    bool used_simd_filter = false;
  };

  // ---- Hooks called by BoggleSolver --------------------------------------

  void BeginSolve(const std::array<char, BOARD_SIZE> &board,
                  const CompactTrie &trie, const SolverTables &tables,
                  const SolverBuffers &buffers);
  /// @param pair_table_entry The 2-letter table entry that was read
  /// @param path_slot Where the 2-cell path was written
  void SeedEdge(uint32_t first_cell, uint32_t second_cell,
                const uint16_t *pair_table_entry, const uint64_t *path_slot);
  void BeginLevel(size_t current_level_path_count,
                  const SolverBuffers &buffers);
  /// @param word_hit_slot Where the word hit was (perhaps speculatively)
  /// written
  /// @param extendable_slot Where the path's ActiveState was written
  /// @param matching_cells Cells whose letter has a child in the node
  void FilterPath(const uint64_t *path, const CompactTrie::Node *trie_node,
                  const uint32_t *word_hit_slot, const void *extendable_slot,
                  uint32_t matching_cells);
  void BeginExpandPass(size_t extendable_path_count);
  /// @param entry Address of the entry in the solver's paths_to_extend_
  /// @param entry_value The entry as read, before an in-place write
  /// overwrites it
  /// @param next_level_slots The two path slots written in the next level
  /// @param compacted_slot Where the entry was written back for the next pass
  void ExpandEntry(const void *entry, const void *entry_value,
                   const uint64_t *next_level_slots,
                   const void *compacted_slot);
  /// @param word_hit The word hit being checked
  /// @param found_bits_block The 64-bit block holding its found bit
  /// @param unique_slot Where it was written if it is the first sighting
  void DedupCandidate(const uint32_t *word_hit, const uint64_t *found_bits_block,
                      const uint32_t *unique_slot, bool is_first_sighting);
  void EmitWords(const uint32_t *word_nodes, size_t word_count,
                 const uint32_t *word_spans,
                 const std::string_view *output_words);
  void ClearFoundBits(const uint32_t *word_nodes, size_t word_count,
                      const uint64_t *found_word_bits);

  // ---- Results -----------------------------------------------------------

  const std::vector<Region> &Regions() const { return regions_; }
  const std::vector<Step> &Steps() const { return steps_; }
  const std::vector<Access> &Accesses() const { return accesses_; }
  const std::array<char, BOARD_SIZE> &Board() const { return board_; }

  /// @brief True if the solver used the SSSE3 filter. The scalar fallback
  /// reads per-letter cell masks that the trace does not record.
  bool UsedSimdFilter() const { return used_simd_filter_; }

  /// @brief Region index of the trie node array
  uint16_t NodesRegion() const { return trie_nodes_region_; }

  /// @brief Region index of the solver's active-path buffer
  uint16_t ActiveRegion() const { return paths_to_extend_region_; }

  /// @brief Region index of the solver's word-hit buffer
  uint16_t FoundNodesRegion() const { return found_word_nodes_region_; }

  /// @brief Region index of the caller's word output, or NO_REGION
  uint16_t OutputRegion() const { return output_region_; }

  /// @brief Finds the region that holds an address
  uint16_t FindRegion(uint64_t address) const;

private:
  /// @return Index of the new region
  uint16_t AddRegion(std::string name, RegionKind kind, const void *base,
                     size_t size_in_bytes, uint32_t element_size);
  /// @brief Points a region at a buffer's current address and size, which
  /// change when the solver resizes or swaps its buffers
  void Rebase(uint16_t region_index, const Buffer &buffer);
  /// @brief Starts a step; accesses recorded after this belong to it
  Step &PushStep(StepKind kind);
  /// @brief Closes a step, copying in its access count and queue sizes
  void Finish(Step &step);
  void Read(const void *address, uint32_t size_in_bytes);
  void Write(const void *address, uint32_t size_in_bytes,
             bool speculative = false);

  std::array<char, BOARD_SIZE> board_{};
  bool used_simd_filter_ = false;
  SolverTables tables_;

  std::vector<Region> regions_;
  std::vector<Step> steps_;
  std::vector<Access> accesses_;

  uint16_t trie_nodes_region_ = NO_REGION;
  // The solver swaps its current and next level buffers every level, so
  // these two regions are named by buffer, not by role
  uint16_t paths_buffer_a_region_ = NO_REGION;
  uint16_t paths_buffer_b_region_ = NO_REGION;
  uint16_t paths_to_extend_region_ = NO_REGION;
  uint16_t found_word_nodes_region_ = NO_REGION;
  uint16_t found_word_bits_region_ = NO_REGION;
  uint16_t output_region_ = NO_REGION;

  // Running state copied into every step
  uint8_t current_level_ = 0; // cells in the paths being read
  uint8_t current_pass_ = 0;  // Phase B compaction pass
  uint32_t levels_begun_ = 0;
  uint32_t passes_begun_ = 0;
  uint32_t seed_edges_traced_ = 0;
  // Start cell of the previous seed edge, to record its once-per-cell loads
  uint32_t previous_seed_first_cell_ = 0xFFFFFFFF;
  // Only the queue size and region fields are used; see Finish()
  Step running_queue_state_;
  // Start of the solver's paths_to_extend_ buffer, to turn addresses into
  // entry indices
  const uint8_t *paths_to_extend_start_ = nullptr;
};

#endif // SOLVE_TRACE_H
