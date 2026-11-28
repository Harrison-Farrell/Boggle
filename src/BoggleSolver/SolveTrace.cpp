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
  uint32_t trie_node_mask;
  uint32_t first_child_index;
  uint32_t visited_cells;
  uint32_t cells_to_extend_into;
};
static_assert(sizeof(ActiveEntry) == 16);

// Size of the 2-letter table: 27 rows of PAIR_TABLE_STRIDE entries
constexpr size_t PAIR_TABLE_BYTES = (Dictionary::ALPHABET_SIZE + 1) *
                                    CompactTrie::PAIR_TABLE_STRIDE *
                                    sizeof(uint16_t);

// Entries in the solver's letters_before_cell_letter and
// PATH_UPPER_BITS_FOR_CELL tables: one per cell plus entry 32, which
// countr_zero(0) indexes
constexpr uint32_t COUNTR_ZERO_OF_EMPTY_MASK = 32;
constexpr size_t PADDED_CELL_TABLE = COUNTR_ZERO_OF_EMPTY_MASK + 1;

// Marks a cell field of a Step as unused
constexpr uint8_t NO_CELL = 0xFF;
constexpr uint32_t NO_PREVIOUS_SEED_CELL = 0xFFFFFFFF;
} // namespace

uint16_t SolveTrace::AddRegion(std::string name, RegionKind kind,
                               const void *base, size_t size_in_bytes,
                               uint32_t element_size) {
  regions_.push_back(
      {std::move(name), kind, AddressOf(base), size_in_bytes, element_size});
  return static_cast<uint16_t>(regions_.size() - 1);
}

void SolveTrace::Rebase(uint16_t region_index, const Buffer &buffer) {
  regions_[region_index].base = AddressOf(buffer.data);
  regions_[region_index].bytes = buffer.bytes;
}

uint16_t SolveTrace::FindRegion(uint64_t address) const {
  for (size_t region_index = 0; region_index < regions_.size();
       ++region_index) {
    const Region &region = regions_[region_index];
    if (address >= region.base && address < region.base + region.bytes) {
      return static_cast<uint16_t>(region_index);
    }
  }
  return NO_REGION;
}

SolveTrace::Step &SolveTrace::PushStep(StepKind kind) {
  Step new_step;
  new_step.kind = kind;
  new_step.level = current_level_;
  new_step.pass = current_pass_;
  new_step.first_access = static_cast<uint32_t>(accesses_.size());
  steps_.push_back(new_step);
  return steps_.back();
}

void SolveTrace::Finish(Step &step) {
  step.access_count =
      static_cast<uint32_t>(accesses_.size()) - step.first_access;
  step.level_size = running_queue_state_.level_size;
  step.active_size = running_queue_state_.active_size;
  step.next_size = running_queue_state_.next_size;
  step.found_size = running_queue_state_.found_size;
  step.unique_size = running_queue_state_.unique_size;
  step.level_region = running_queue_state_.level_region;
  step.next_region = running_queue_state_.next_region;
}

void SolveTrace::Read(const void *address, uint32_t size_in_bytes) {
  Access access;
  access.address = AddressOf(address);
  access.step = static_cast<uint32_t>(steps_.size() - 1);
  access.region = FindRegion(access.address);
  if (access.region != NO_REGION) {
    access.offset =
        static_cast<uint32_t>(access.address - regions_[access.region].base);
  }
  access.size = static_cast<uint8_t>(size_in_bytes);
  accesses_.push_back(access);
}

void SolveTrace::Write(const void *address, uint32_t size_in_bytes,
                       bool speculative) {
  Read(address, size_in_bytes);
  Access &access = accesses_.back();
  access.write = true;
  access.speculative = speculative;
  std::memcpy(access.value.data(), address,
              std::min<size_t>(size_in_bytes, sizeof(access.value)));
}

void SolveTrace::BeginSolve(const std::array<char, BOARD_SIZE> &board,
                            const CompactTrie &trie,
                            const SolverTables &tables,
                            const SolverBuffers &buffers) {
  board_ = board;
  used_simd_filter_ = tables.used_simd_filter;
  tables_ = tables;
  regions_.clear();
  steps_.clear();
  accesses_.clear();
  running_queue_state_ = {};
  current_level_ = 0;
  current_pass_ = 0;
  levels_begun_ = 0;
  passes_begun_ = 0;
  seed_edges_traced_ = 0;
  previous_seed_first_cell_ = NO_PREVIOUS_SEED_CELL;
  output_region_ = NO_REGION;

  AddRegion("board (input)", RegionKind::Input, board.data(), BOARD_SIZE, 1);
  AddRegion("letter_index_by_cell", RegionKind::Stack,
            tables.letter_index_by_cell, BOARD_SIZE, 1);
  AddRegion("letters_before_cell_letter", RegionKind::Stack,
            tables.letters_before_cell_letter,
            PADDED_CELL_TABLE * sizeof(uint32_t), sizeof(uint32_t));
  AddRegion("NEIGHBOUR_MASKS", RegionKind::Constant, tables.neighbour_masks,
            BOARD_SIZE * sizeof(uint32_t), sizeof(uint32_t));
  AddRegion("PATH_UPPER_BITS_FOR_CELL", RegionKind::Constant,
            tables.path_upper_bits_for_cell,
            PADDED_CELL_TABLE * sizeof(uint64_t), sizeof(uint64_t));
  AddRegion("pair table", RegionKind::Trie, trie.GetPairNodeTable(),
            PAIR_TABLE_BYTES, sizeof(uint16_t));
  trie_nodes_region_ =
      AddRegion("trie nodes", RegionKind::Trie, trie.GetNodesData(),
                trie.GetTotalNodes() * sizeof(CompactTrie::Node),
                sizeof(CompactTrie::Node));
  AddRegion("word spans", RegionKind::Trie, trie.GetWordSpansData(),
            trie.GetTotalNodes() * sizeof(uint32_t), sizeof(uint32_t));
  paths_buffer_a_region_ = AddRegion(
      "paths A", RegionKind::SolverBuffer, buffers.current_level_paths.data,
      buffers.current_level_paths.bytes, sizeof(uint64_t));
  paths_buffer_b_region_ = AddRegion(
      "paths B", RegionKind::SolverBuffer, buffers.next_level_paths.data,
      buffers.next_level_paths.bytes, sizeof(uint64_t));
  paths_to_extend_region_ = AddRegion(
      "paths_to_extend_", RegionKind::SolverBuffer, buffers.paths_to_extend.data,
      buffers.paths_to_extend.bytes, sizeof(ActiveEntry));
  found_word_nodes_region_ =
      AddRegion("found_word_nodes_", RegionKind::SolverBuffer,
                buffers.found_word_nodes.data, buffers.found_word_nodes.bytes,
                sizeof(uint32_t));
  found_word_bits_region_ =
      AddRegion("found_word_bits_", RegionKind::SolverBuffer,
                buffers.found_word_bits.data, buffers.found_word_bits.bytes,
                sizeof(uint64_t));
  paths_to_extend_start_ =
      static_cast<const uint8_t *>(buffers.paths_to_extend.data);
  running_queue_state_.level_region = paths_buffer_a_region_;
  running_queue_state_.next_region = paths_buffer_b_region_;

  // Letters to indices: one 16-byte load and store, then the scalar loop
  // that fills letters_before_cell_letter
  Step &step = PushStep(StepKind::PrepareLetters);
  Read(board.data(), BOARD_SIZE);
  Write(tables.letter_index_by_cell, BOARD_SIZE);
  for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
    Write(&tables.letters_before_cell_letter[cell], sizeof(uint32_t));
  }
  Write(&tables.letters_before_cell_letter[COUNTR_ZERO_OF_EMPTY_MASK],
        sizeof(uint32_t));
  Finish(step);

  // Seeding writes the 2-cell paths of the first level
  current_level_ = 2;
}

void SolveTrace::SeedEdge(uint32_t first_cell, uint32_t second_cell,
                          const uint16_t *pair_table_entry,
                          const uint64_t *path_slot) {
  Step &step = PushStep(StepKind::SeedEdge);
  step.index = seed_edges_traced_++;
  step.cell0 = static_cast<uint8_t>(first_cell);
  step.cell1 = static_cast<uint8_t>(second_cell);

  // The row and neighbour mask are loaded once per start cell
  if (first_cell != previous_seed_first_cell_) {
    Read(&tables_.letter_index_by_cell[first_cell], 1);
    Read(&tables_.neighbour_masks[first_cell], sizeof(uint32_t));
    previous_seed_first_cell_ = first_cell;
  }
  Read(&tables_.letter_index_by_cell[second_cell], 1);
  Read(pair_table_entry, sizeof(uint16_t));
  Read(&tables_.path_upper_bits_for_cell[second_cell], sizeof(uint64_t));

  const uint32_t depth2_node = *pair_table_entry;
  step.node = depth2_node;
  step.kept = depth2_node != 0;
  step.emitted = step.kept ? 1 : 0;
  step.visited = static_cast<uint16_t>((1U << first_cell) | (1U << second_cell));
  step.neighbours =
      static_cast<uint16_t>(tables_.neighbour_masks[second_cell]);
  step.write_index = static_cast<uint32_t>(
      (AddressOf(path_slot) -
       regions_[running_queue_state_.level_region].base) /
      sizeof(uint64_t));
  Write(path_slot, sizeof(uint64_t), !step.kept);

  running_queue_state_.level_size += step.emitted;
  Finish(step);
}

void SolveTrace::BeginLevel(size_t current_level_path_count,
                            const SolverBuffers &buffers) {
  if (levels_begun_++ > 0) {
    ++current_level_;
  }
  current_pass_ = 0;
  passes_begun_ = 0;

  // The solver's current and next level buffers swap every level. Follow
  // them by address, in case a resize moved one of them.
  const uint64_t current_level_address =
      AddressOf(buffers.current_level_paths.data);
  const uint64_t next_level_address = AddressOf(buffers.next_level_paths.data);
  const bool buffer_b_holds_current_level =
      current_level_address == regions_[paths_buffer_b_region_].base ||
      next_level_address == regions_[paths_buffer_a_region_].base;
  const uint16_t current_level_region = buffer_b_holds_current_level
                                            ? paths_buffer_b_region_
                                            : paths_buffer_a_region_;
  const uint16_t next_level_region = buffer_b_holds_current_level
                                         ? paths_buffer_a_region_
                                         : paths_buffer_b_region_;
  Rebase(current_level_region, buffers.current_level_paths);
  Rebase(next_level_region, buffers.next_level_paths);
  Rebase(paths_to_extend_region_, buffers.paths_to_extend);
  Rebase(found_word_nodes_region_, buffers.found_word_nodes);
  Rebase(found_word_bits_region_, buffers.found_word_bits);
  paths_to_extend_start_ =
      static_cast<const uint8_t *>(buffers.paths_to_extend.data);

  running_queue_state_.level_region = current_level_region;
  running_queue_state_.next_region = next_level_region;
  running_queue_state_.level_size =
      static_cast<uint32_t>(current_level_path_count);
  running_queue_state_.active_size = 0;
  running_queue_state_.next_size = 0;

  Step &step = PushStep(StepKind::BeginLevel);
  Finish(step);
}

void SolveTrace::FilterPath(const uint64_t *path,
                            const CompactTrie::Node *trie_node,
                            const uint32_t *word_hit_slot,
                            const void *extendable_slot,
                            uint32_t matching_cells) {
  Step &step = PushStep(StepKind::FilterPath);
  step.index = static_cast<uint32_t>(
      (AddressOf(path) - regions_[running_queue_state_.level_region].base) /
      sizeof(uint64_t));

  const uint64_t packed_path = *path;
  const CompactTrie::Node node_value = *trie_node;
  step.node = static_cast<uint32_t>(packed_path);
  step.neighbours = static_cast<uint16_t>(packed_path >> 32);
  step.visited = static_cast<uint16_t>(packed_path >> 48);
  step.mask = node_value.mask;
  step.first_child = node_value.first_child;
  step.is_word = (node_value.mask & CompactTrie::END_OF_WORD_BIT) != 0;
  step.matching = static_cast<uint16_t>(matching_cells);
  step.keep =
      static_cast<uint16_t>(step.neighbours & ~step.visited & matching_cells);
  step.kept = step.keep != 0;
  step.emitted = step.kept ? 1 : 0;
  step.write_index = static_cast<uint32_t>(
      (static_cast<const uint8_t *>(extendable_slot) - paths_to_extend_start_) /
      sizeof(ActiveEntry));

  Read(path, sizeof(uint64_t));
  Read(trie_node, sizeof(CompactTrie::Node));
  Write(word_hit_slot, sizeof(uint32_t), !step.is_word);
  Write(extendable_slot, sizeof(ActiveEntry), !step.kept);

  running_queue_state_.found_size += step.is_word ? 1 : 0;
  running_queue_state_.active_size += step.emitted;
  Finish(step);
}

void SolveTrace::BeginExpandPass(size_t extendable_path_count) {
  current_pass_ = static_cast<uint8_t>(passes_begun_++);
  running_queue_state_.active_size =
      static_cast<uint32_t>(extendable_path_count);
  Step &step = PushStep(StepKind::BeginExpandPass);
  Finish(step);
}

void SolveTrace::ExpandEntry(const void *entry, const void *entry_value,
                             const uint64_t *next_level_slots,
                             const void *compacted_slot) {
  Step &step = PushStep(StepKind::ExpandEntry);
  ActiveEntry entry_as_read;
  std::memcpy(&entry_as_read, entry_value, sizeof(entry_as_read));

  // Same cell choice as the solver: the lowest one or two remaining cells
  const uint32_t cells_to_extend_into = entry_as_read.cells_to_extend_into;
  const auto first_new_cell =
      static_cast<uint32_t>(std::countr_zero(cells_to_extend_into));
  const uint32_t cells_after_first =
      cells_to_extend_into & (cells_to_extend_into - 1);
  const auto second_new_cell =
      static_cast<uint32_t>(std::countr_zero(cells_after_first));
  const uint32_t cells_left_for_next_pass =
      cells_after_first & (cells_after_first - 1);
  const bool has_second_cell = cells_after_first != 0;

  step.index = static_cast<uint32_t>(
      (static_cast<const uint8_t *>(entry) - paths_to_extend_start_) /
      sizeof(ActiveEntry));
  step.write_index = static_cast<uint32_t>(
      (static_cast<const uint8_t *>(compacted_slot) - paths_to_extend_start_) /
      sizeof(ActiveEntry));
  step.mask = entry_as_read.trie_node_mask;
  step.first_child = entry_as_read.first_child_index;
  step.visited = static_cast<uint16_t>(entry_as_read.visited_cells);
  step.keep = static_cast<uint16_t>(cells_to_extend_into);
  step.cell0 = static_cast<uint8_t>(first_new_cell);
  step.cell1 = has_second_cell ? static_cast<uint8_t>(second_new_cell) : NO_CELL;
  step.child0 = static_cast<uint32_t>(next_level_slots[0]);
  step.child1 =
      has_second_cell ? static_cast<uint32_t>(next_level_slots[1]) : 0;
  step.emitted = has_second_cell ? 2 : 1;
  step.kept = cells_left_for_next_pass != 0;

  Read(entry, sizeof(ActiveEntry));
  Read(&tables_.letters_before_cell_letter[first_new_cell], sizeof(uint32_t));
  Read(&tables_.letters_before_cell_letter[second_new_cell], sizeof(uint32_t));
  Read(&tables_.path_upper_bits_for_cell[first_new_cell], sizeof(uint64_t));
  Read(&tables_.path_upper_bits_for_cell[second_new_cell], sizeof(uint64_t));
  Write(&next_level_slots[0], sizeof(uint64_t));
  Write(&next_level_slots[1], sizeof(uint64_t), !has_second_cell);
  Write(compacted_slot, sizeof(ActiveEntry), cells_left_for_next_pass == 0);

  running_queue_state_.next_size += step.emitted;
  Finish(step);
}

void SolveTrace::DedupCandidate(const uint32_t *word_hit,
                                const uint64_t *found_bits_block,
                                const uint32_t *unique_slot,
                                bool is_first_sighting) {
  current_level_ = 0;
  Step &step = PushStep(StepKind::DedupCandidate);
  const uint64_t found_word_nodes_base =
      regions_[found_word_nodes_region_].base;
  step.index = static_cast<uint32_t>(
      (AddressOf(word_hit) - found_word_nodes_base) / sizeof(uint32_t));
  step.write_index = static_cast<uint32_t>(
      (AddressOf(unique_slot) - found_word_nodes_base) / sizeof(uint32_t));
  step.node = *word_hit;
  step.is_word = true;
  step.kept = is_first_sighting;
  step.emitted = is_first_sighting ? 1 : 0;

  Read(word_hit, sizeof(uint32_t));
  Read(found_bits_block, sizeof(uint64_t));
  Write(found_bits_block, sizeof(uint64_t));
  Write(unique_slot, sizeof(uint32_t), !is_first_sighting);

  running_queue_state_.unique_size += step.emitted;
  Finish(step);
}

void SolveTrace::EmitWords(const uint32_t *word_nodes, size_t word_count,
                           const uint32_t *word_spans,
                           const std::string_view *output_words) {
  if (word_count == 0) {
    return;
  }
  output_region_ = AddRegion("found_words (output)", RegionKind::Output,
                             output_words,
                             word_count * sizeof(std::string_view),
                             sizeof(std::string_view));
  for (size_t word_index = 0; word_index < word_count; ++word_index) {
    Step &step = PushStep(StepKind::EmitWord);
    step.index = static_cast<uint32_t>(word_index);
    step.write_index = static_cast<uint32_t>(word_index);
    step.node = word_nodes[word_index];
    step.is_word = true;
    step.kept = true;
    step.emitted = 1;
    Read(&word_nodes[word_index], sizeof(uint32_t));
    Read(&word_spans[word_nodes[word_index]], sizeof(uint32_t));
    Write(&output_words[word_index], sizeof(std::string_view));
    Finish(step);
  }
}

void SolveTrace::ClearFoundBits(const uint32_t *word_nodes, size_t word_count,
                                const uint64_t *found_word_bits) {
  for (size_t word_index = 0; word_index < word_count; ++word_index) {
    Step &step = PushStep(StepKind::ClearFoundBits);
    step.index = static_cast<uint32_t>(word_index);
    step.node = word_nodes[word_index];
    Read(&word_nodes[word_index], sizeof(uint32_t));
    Write(&found_word_bits[word_nodes[word_index] >> 6], sizeof(uint64_t));
    Finish(step);
  }
}
