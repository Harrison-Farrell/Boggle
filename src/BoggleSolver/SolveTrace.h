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

  /// @brief The solver buffers, in the solver's naming
  struct SolverBuffers {
    Buffer level;
    Buffer next_level;
    Buffer active;
    Buffer found_nodes;
    Buffer found_bits;
  };

  /// @brief The per-solve and constant lookup tables of the solver
  struct SolverTables {
    const uint8_t *clamped_letters = nullptr; // 16 entries
    const uint32_t *lower_letters = nullptr;  // 33 entries
    const uint32_t *neighbour_masks = nullptr; // 16 entries
    const uint64_t *cell_packed = nullptr;     // 33 entries
    bool simd = false; // true if the SSSE3 filter was compiled in
  };

  // ---- Hooks called by BoggleSolver --------------------------------------

  void BeginSolve(const std::array<char, BOARD_SIZE> &board,
                  const CompactTrie &trie, const SolverTables &tables,
                  const SolverBuffers &buffers);
  void SeedEdge(uint32_t c0, uint32_t c1, const uint16_t *pair_entry,
                const uint64_t *slot);
  void BeginLevel(size_t level_size, const SolverBuffers &buffers);
  void FilterPath(const uint64_t *path, const CompactTrie::Node *node,
                  const uint32_t *found_slot, const void *active_slot,
                  uint32_t matching);
  void BeginExpandPass(size_t active_count);
  /// @param entry Address of the active entry in active_
  /// @param entry_value The entry as read, before an in-place write
  /// overwrites it
  void ExpandEntry(const void *entry, const void *entry_value,
                   const uint64_t *next_slot, const void *write_slot);
  void DedupCandidate(const uint32_t *candidate, const uint64_t *bits_block,
                      const uint32_t *out_slot, bool is_new);
  void EmitWords(const uint32_t *nodes, size_t count,
                 const uint32_t *spans, const std::string_view *out);
  void ClearFoundBits(const uint32_t *nodes, size_t count,
                      const uint64_t *found_bits);

  // ---- Results -----------------------------------------------------------

  const std::vector<Region> &Regions() const { return regions_; }
  const std::vector<Step> &Steps() const { return steps_; }
  const std::vector<Access> &Accesses() const { return accesses_; }
  const std::array<char, BOARD_SIZE> &Board() const { return board_; }

  /// @brief True if the solver used the SSSE3 filter. The scalar fallback
  /// reads per-letter cell masks that the trace does not record.
  bool UsedSimdFilter() const { return simd_; }

  /// @brief Region index of the trie node array
  uint16_t NodesRegion() const { return nodes_region_; }

  /// @brief Region index of the solver's active-path buffer
  uint16_t ActiveRegion() const { return active_region_; }

  /// @brief Region index of the solver's word-hit buffer
  uint16_t FoundNodesRegion() const { return found_nodes_region_; }

  /// @brief Region index of the caller's word output, or NO_REGION
  uint16_t OutputRegion() const { return output_region_; }

  /// @brief Finds the region that holds an address
  uint16_t FindRegion(uint64_t address) const;

private:
  uint16_t AddRegion(std::string name, RegionKind kind, const void *base,
                     size_t bytes, uint32_t element);
  void Rebase(uint16_t region, const Buffer &buffer);
  Step &PushStep(StepKind kind);
  void Finish(Step &step);
  void Read(const void *address, uint32_t size);
  void Write(const void *address, uint32_t size, bool speculative = false);

  std::array<char, BOARD_SIZE> board_{};
  bool simd_ = false;
  SolverTables tables_;

  std::vector<Region> regions_;
  std::vector<Step> steps_;
  std::vector<Access> accesses_;

  uint16_t nodes_region_ = NO_REGION;
  uint16_t paths_a_region_ = NO_REGION;
  uint16_t paths_b_region_ = NO_REGION;
  uint16_t active_region_ = NO_REGION;
  uint16_t found_nodes_region_ = NO_REGION;
  uint16_t found_bits_region_ = NO_REGION;
  uint16_t output_region_ = NO_REGION;

  // Running state copied into every step
  uint8_t level_ = 0;
  uint8_t pass_ = 0;
  uint32_t levels_begun_ = 0;
  uint32_t passes_begun_ = 0;
  uint32_t seeds_ = 0;
  uint32_t last_seed_cell_ = 0xFFFFFFFF;
  Step counters_;
  const uint8_t *active_base_ = nullptr;
};

#endif // SOLVE_TRACE_H
