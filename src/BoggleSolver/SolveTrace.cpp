#include "SolveTrace.h"

// system includes
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "Dictionary/CompactTrie.h"

namespace {
uint64_t AddressOf(const void *pointer) {
  return reinterpret_cast<uint64_t>(pointer);
}

// Mirrors BoggleSolver::ActiveState, which is private to the solver
struct ActiveEntry {
  uint32_t mask;
  uint32_t first_child;
  uint32_t visited;
  uint32_t keep;
};
static_assert(sizeof(ActiveEntry) == 16);

// Size of the 2-letter table: 27 rows of PAIR_TABLE_STRIDE entries
constexpr size_t PAIR_TABLE_BYTES = (Dictionary::ALPHABET_SIZE + 1) *
                                    CompactTrie::PAIR_TABLE_STRIDE *
                                    sizeof(uint16_t);

// Entries in the solver's lower_letters and CELL_PACKED tables: one per cell
// plus entry 32, which countr_zero(0) indexes
constexpr size_t PADDED_CELL_TABLE = 33;
} // namespace

uint16_t SolveTrace::AddRegion(std::string name, RegionKind kind,
                               const void *base, size_t bytes,
                               uint32_t element) {
  regions_.push_back({std::move(name), kind, AddressOf(base), bytes, element});
  return static_cast<uint16_t>(regions_.size() - 1);
}

void SolveTrace::Rebase(uint16_t region, const Buffer &buffer) {
  regions_[region].base = AddressOf(buffer.data);
  regions_[region].bytes = buffer.bytes;
}

uint16_t SolveTrace::FindRegion(uint64_t address) const {
  for (size_t i = 0; i < regions_.size(); ++i) {
    const Region &region = regions_[i];
    if (address >= region.base && address < region.base + region.bytes) {
      return static_cast<uint16_t>(i);
    }
  }
  return NO_REGION;
}

SolveTrace::Step &SolveTrace::PushStep(StepKind kind) {
  Step step;
  step.kind = kind;
  step.level = level_;
  step.pass = pass_;
  step.first_access = static_cast<uint32_t>(accesses_.size());
  steps_.push_back(step);
  return steps_.back();
}

void SolveTrace::Finish(Step &step) {
  step.access_count =
      static_cast<uint32_t>(accesses_.size()) - step.first_access;
  step.level_size = counters_.level_size;
  step.active_size = counters_.active_size;
  step.next_size = counters_.next_size;
  step.found_size = counters_.found_size;
  step.unique_size = counters_.unique_size;
  step.level_region = counters_.level_region;
  step.next_region = counters_.next_region;
}

void SolveTrace::Read(const void *address, uint32_t size) {
  Access access;
  access.address = AddressOf(address);
  access.step = static_cast<uint32_t>(steps_.size() - 1);
  access.region = FindRegion(access.address);
  if (access.region != NO_REGION) {
    access.offset =
        static_cast<uint32_t>(access.address - regions_[access.region].base);
  }
  access.size = static_cast<uint8_t>(size);
  accesses_.push_back(access);
}

void SolveTrace::Write(const void *address, uint32_t size, bool speculative) {
  Read(address, size);
  Access &access = accesses_.back();
  access.write = true;
  access.speculative = speculative;
  std::memcpy(access.value.data(), address,
              std::min<size_t>(size, sizeof(access.value)));
}

void SolveTrace::BeginSolve(const std::array<char, BOARD_SIZE> &board,
                            const CompactTrie &trie,
                            const SolverTables &tables,
                            const SolverBuffers &buffers) {
  board_ = board;
  simd_ = tables.simd;
  tables_ = tables;
  regions_.clear();
  steps_.clear();
  accesses_.clear();
  counters_ = {};
  level_ = 0;
  pass_ = 0;
  levels_begun_ = 0;
  passes_begun_ = 0;
  seeds_ = 0;
  last_seed_cell_ = 0xFFFFFFFF;
  output_region_ = NO_REGION;

  AddRegion("board (input)", RegionKind::Input, board.data(), BOARD_SIZE, 1);
  AddRegion("clamped_letters", RegionKind::Stack, tables.clamped_letters,
            BOARD_SIZE, 1);
  AddRegion("lower_letters", RegionKind::Stack, tables.lower_letters,
            PADDED_CELL_TABLE * sizeof(uint32_t), sizeof(uint32_t));
  AddRegion("NEIGHBOUR_MASKS", RegionKind::Constant, tables.neighbour_masks,
            BOARD_SIZE * sizeof(uint32_t), sizeof(uint32_t));
  AddRegion("CELL_PACKED", RegionKind::Constant, tables.cell_packed,
            PADDED_CELL_TABLE * sizeof(uint64_t), sizeof(uint64_t));
  AddRegion("pair table", RegionKind::Trie, trie.GetPairNodeTable(),
            PAIR_TABLE_BYTES, sizeof(uint16_t));
  nodes_region_ =
      AddRegion("trie nodes", RegionKind::Trie, trie.GetNodesData(),
                trie.GetTotalNodes() * sizeof(CompactTrie::Node),
                sizeof(CompactTrie::Node));
  AddRegion("word spans", RegionKind::Trie, trie.GetWordSpansData(),
            trie.GetTotalNodes() * sizeof(uint32_t), sizeof(uint32_t));
  paths_a_region_ =
      AddRegion("paths A", RegionKind::SolverBuffer, buffers.level.data,
                buffers.level.bytes, sizeof(uint64_t));
  paths_b_region_ =
      AddRegion("paths B", RegionKind::SolverBuffer, buffers.next_level.data,
                buffers.next_level.bytes, sizeof(uint64_t));
  active_region_ =
      AddRegion("active_", RegionKind::SolverBuffer, buffers.active.data,
                buffers.active.bytes, sizeof(ActiveEntry));
  found_nodes_region_ = AddRegion(
      "found_word_nodes_", RegionKind::SolverBuffer, buffers.found_nodes.data,
      buffers.found_nodes.bytes, sizeof(uint32_t));
  found_bits_region_ = AddRegion(
      "found_word_bits_", RegionKind::SolverBuffer, buffers.found_bits.data,
      buffers.found_bits.bytes, sizeof(uint64_t));
  active_base_ = static_cast<const uint8_t *>(buffers.active.data);
  counters_.level_region = paths_a_region_;
  counters_.next_region = paths_b_region_;

  // Letters to indices: one 16-byte load and store, then the scalar loop
  // that fills lower_letters
  Step &step = PushStep(StepKind::PrepareLetters);
  Read(board.data(), BOARD_SIZE);
  Write(tables.clamped_letters, BOARD_SIZE);
  for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
    Write(&tables.lower_letters[cell], sizeof(uint32_t));
  }
  Write(&tables.lower_letters[32], sizeof(uint32_t));
  Finish(step);

  // Seeding writes the 2-cell paths of the first level
  level_ = 2;
}

void SolveTrace::SeedEdge(uint32_t c0, uint32_t c1,
                          const uint16_t *pair_entry, const uint64_t *slot) {
  Step &step = PushStep(StepKind::SeedEdge);
  step.index = seeds_++;
  step.cell0 = static_cast<uint8_t>(c0);
  step.cell1 = static_cast<uint8_t>(c1);

  // The row and neighbour mask are loaded once per start cell
  if (c0 != last_seed_cell_) {
    Read(&tables_.clamped_letters[c0], 1);
    Read(&tables_.neighbour_masks[c0], sizeof(uint32_t));
    last_seed_cell_ = c0;
  }
  Read(&tables_.clamped_letters[c1], 1);
  Read(pair_entry, sizeof(uint16_t));
  Read(&tables_.cell_packed[c1], sizeof(uint64_t));

  const uint32_t node = *pair_entry;
  step.node = node;
  step.kept = node != 0;
  step.emitted = step.kept ? 1 : 0;
  step.visited = static_cast<uint16_t>((1U << c0) | (1U << c1));
  step.neighbours = static_cast<uint16_t>(tables_.neighbour_masks[c1]);
  step.write_index = static_cast<uint32_t>(
      (AddressOf(slot) - regions_[counters_.level_region].base) /
      sizeof(uint64_t));
  Write(slot, sizeof(uint64_t), !step.kept);

  counters_.level_size += step.emitted;
  Finish(step);
}

void SolveTrace::BeginLevel(size_t level_size, const SolverBuffers &buffers) {
  if (levels_begun_++ > 0) {
    ++level_;
  }
  pass_ = 0;
  passes_begun_ = 0;

  // level_ and next_level_ swap every level. Follow them by address, in case
  // a resize moved one of them.
  const uint64_t level = AddressOf(buffers.level.data);
  const uint64_t next = AddressOf(buffers.next_level.data);
  const bool b_is_level = level == regions_[paths_b_region_].base ||
                          next == regions_[paths_a_region_].base;
  const uint16_t level_region = b_is_level ? paths_b_region_ : paths_a_region_;
  const uint16_t next_region = b_is_level ? paths_a_region_ : paths_b_region_;
  Rebase(level_region, buffers.level);
  Rebase(next_region, buffers.next_level);
  Rebase(active_region_, buffers.active);
  Rebase(found_nodes_region_, buffers.found_nodes);
  Rebase(found_bits_region_, buffers.found_bits);
  active_base_ = static_cast<const uint8_t *>(buffers.active.data);

  counters_.level_region = level_region;
  counters_.next_region = next_region;
  counters_.level_size = static_cast<uint32_t>(level_size);
  counters_.active_size = 0;
  counters_.next_size = 0;

  Step &step = PushStep(StepKind::BeginLevel);
  Finish(step);
}

void SolveTrace::FilterPath(const uint64_t *path, const CompactTrie::Node *node,
                            const uint32_t *found_slot,
                            const void *active_slot, uint32_t matching) {
  Step &step = PushStep(StepKind::FilterPath);
  step.index = static_cast<uint32_t>(
      (AddressOf(path) - regions_[counters_.level_region].base) /
      sizeof(uint64_t));

  const uint64_t packed = *path;
  const CompactTrie::Node trie_node = *node;
  step.node = static_cast<uint32_t>(packed);
  step.neighbours = static_cast<uint16_t>(packed >> 32);
  step.visited = static_cast<uint16_t>(packed >> 48);
  step.mask = trie_node.mask;
  step.first_child = trie_node.first_child;
  step.is_word = (trie_node.mask & CompactTrie::END_OF_WORD_BIT) != 0;
  step.matching = static_cast<uint16_t>(matching);
  step.keep = static_cast<uint16_t>(step.neighbours & ~step.visited & matching);
  step.kept = step.keep != 0;
  step.emitted = step.kept ? 1 : 0;
  step.write_index = static_cast<uint32_t>(
      (static_cast<const uint8_t *>(active_slot) - active_base_) /
      sizeof(ActiveEntry));

  Read(path, sizeof(uint64_t));
  Read(node, sizeof(CompactTrie::Node));
  Write(found_slot, sizeof(uint32_t), !step.is_word);
  Write(active_slot, sizeof(ActiveEntry), !step.kept);

  counters_.found_size += step.is_word ? 1 : 0;
  counters_.active_size += step.emitted;
  Finish(step);
}

void SolveTrace::BeginExpandPass(size_t active_count) {
  pass_ = static_cast<uint8_t>(passes_begun_++);
  counters_.active_size = static_cast<uint32_t>(active_count);
  Step &step = PushStep(StepKind::BeginExpandPass);
  Finish(step);
}

void SolveTrace::ExpandEntry(const void *entry, const void *entry_value,
                             const uint64_t *next_slot,
                             const void *write_slot) {
  Step &step = PushStep(StepKind::ExpandEntry);
  ActiveEntry state;
  std::memcpy(&state, entry_value, sizeof(state));

  const auto c0 = static_cast<uint32_t>(std::countr_zero(state.keep));
  const uint32_t k1 = state.keep & (state.keep - 1);
  const auto c1 = static_cast<uint32_t>(std::countr_zero(k1));
  const uint32_t k2 = k1 & (k1 - 1);

  step.index = static_cast<uint32_t>(
      (static_cast<const uint8_t *>(entry) - active_base_) /
      sizeof(ActiveEntry));
  step.write_index = static_cast<uint32_t>(
      (static_cast<const uint8_t *>(write_slot) - active_base_) /
      sizeof(ActiveEntry));
  step.mask = state.mask;
  step.first_child = state.first_child;
  step.visited = static_cast<uint16_t>(state.visited);
  step.keep = static_cast<uint16_t>(state.keep);
  step.cell0 = static_cast<uint8_t>(c0);
  step.cell1 = k1 != 0 ? static_cast<uint8_t>(c1) : 0xFF;
  step.child0 = static_cast<uint32_t>(next_slot[0]);
  step.child1 = k1 != 0 ? static_cast<uint32_t>(next_slot[1]) : 0;
  step.emitted = k1 != 0 ? 2 : 1;
  step.kept = k2 != 0;

  Read(entry, sizeof(ActiveEntry));
  Read(&tables_.lower_letters[c0], sizeof(uint32_t));
  Read(&tables_.lower_letters[c1], sizeof(uint32_t));
  Read(&tables_.cell_packed[c0], sizeof(uint64_t));
  Read(&tables_.cell_packed[c1], sizeof(uint64_t));
  Write(&next_slot[0], sizeof(uint64_t));
  Write(&next_slot[1], sizeof(uint64_t), k1 == 0);
  Write(write_slot, sizeof(ActiveEntry), k2 == 0);

  counters_.next_size += step.emitted;
  Finish(step);
}

void SolveTrace::DedupCandidate(const uint32_t *candidate,
                                const uint64_t *bits_block,
                                const uint32_t *out_slot, bool is_new) {
  level_ = 0;
  Step &step = PushStep(StepKind::DedupCandidate);
  const uint64_t base = regions_[found_nodes_region_].base;
  step.index =
      static_cast<uint32_t>((AddressOf(candidate) - base) / sizeof(uint32_t));
  step.write_index =
      static_cast<uint32_t>((AddressOf(out_slot) - base) / sizeof(uint32_t));
  step.node = *candidate;
  step.is_word = true;
  step.kept = is_new;
  step.emitted = is_new ? 1 : 0;

  Read(candidate, sizeof(uint32_t));
  Read(bits_block, sizeof(uint64_t));
  Write(bits_block, sizeof(uint64_t));
  Write(out_slot, sizeof(uint32_t), !is_new);

  counters_.unique_size += step.emitted;
  Finish(step);
}

void SolveTrace::EmitWords(const uint32_t *nodes, size_t count,
                           const uint32_t *spans,
                           const std::string_view *out) {
  if (count == 0) {
    return;
  }
  output_region_ =
      AddRegion("found_words (output)", RegionKind::Output, out,
                count * sizeof(std::string_view), sizeof(std::string_view));
  for (size_t i = 0; i < count; ++i) {
    Step &step = PushStep(StepKind::EmitWord);
    step.index = static_cast<uint32_t>(i);
    step.write_index = static_cast<uint32_t>(i);
    step.node = nodes[i];
    step.is_word = true;
    step.kept = true;
    step.emitted = 1;
    Read(&nodes[i], sizeof(uint32_t));
    Read(&spans[nodes[i]], sizeof(uint32_t));
    Write(&out[i], sizeof(std::string_view));
    Finish(step);
  }
}

void SolveTrace::ClearFoundBits(const uint32_t *nodes, size_t count,
                                const uint64_t *found_bits) {
  for (size_t i = 0; i < count; ++i) {
    Step &step = PushStep(StepKind::ClearFoundBits);
    step.index = static_cast<uint32_t>(i);
    step.node = nodes[i];
    Read(&nodes[i], sizeof(uint32_t));
    Write(&found_bits[nodes[i] >> 6], sizeof(uint64_t));
    Finish(step);
  }
}
