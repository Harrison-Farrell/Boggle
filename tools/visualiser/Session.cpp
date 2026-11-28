#include "Session.h"

// system includes
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "BoggleSolver/BoggleSolver.h"
#include "BoggleSolver/SolveTrace.h"
#include "CacheModel.h"
#include "Dictionary/CompactTrie.h"
#include "Dictionary/Dictionary.h"

namespace {
using StepKind = SolveTrace::StepKind;
using RegionKind = SolveTrace::RegionKind;

constexpr uint32_t LETTER_MASK = (1U << Dictionary::ALPHABET_SIZE) - 1;
constexpr uint32_t LETTER_Q = 'Q' - 'A';

// Seed for the boards that warm the cache model, kept apart from the
// board being traced
constexpr uint32_t WARMUP_SEED_SALT = 0x5bd1e995U;

uint16_t NeighbourMask(uint32_t cell) {
  return static_cast<uint16_t>(BoggleSolver::ADJACENT_CELLS[cell] &
                               INDEX_MASK);
}

uint32_t LetterIndex(char letter) {
  return (static_cast<unsigned char>(letter) & ~0x20U) - 'A';
}

// Steps are grouped into phases by stage, level and (for Phase B) pass
int StageOf(StepKind kind) {
  switch (kind) {
  case StepKind::PrepareLetters:
    return 0;
  case StepKind::SeedEdge:
    return 1;
  case StepKind::BeginLevel:
  case StepKind::FilterPath:
    return 2;
  case StepKind::BeginExpandPass:
  case StepKind::ExpandEntry:
    return 3;
  case StepKind::DedupCandidate:
    return 4;
  case StepKind::EmitWord:
    return 5;
  case StepKind::ClearFoundBits:
    return 6;
  }
  return 0;
}

std::string PhaseLabel(const SolveTrace::Step &step) {
  const std::string level = "Level " + std::to_string(step.level);
  switch (StageOf(step.kind)) {
  case 0:
    return "Prepare letters";
  case 1:
    return "Seed 2-cell paths";
  case 2:
    return level + ": Phase A filter";
  case 3:
    return level + ": Phase B pass " + std::to_string(step.pass + 1);
  case 4:
    return "Deduplicate word hits";
  case 5:
    return "Emit words";
  default:
    return "Clear found bits";
  }
}

size_t LineCount(const SolveTrace::Region &region) {
  return static_cast<size_t>(
      ((region.base % CACHE_LINE_BYTES) + region.bytes + CACHE_LINE_BYTES -
       1) /
      CACHE_LINE_BYTES);
}

bool HasShadow(RegionKind kind) {
  return kind == RegionKind::Stack || kind == RegionKind::SolverBuffer ||
         kind == RegionKind::Output;
}
} // namespace

bool Session::LoadDictionary(const std::string &path) {
  auto dictionary = ReadWordsFromFile(path);
  if (!dictionary) {
    return false;
  }
  dictionary_ = std::move(dictionary);
  dictionary_path_ = path;
  trie_ = BoggleSolver::BuildTrie(dictionary_);
  solver_ = std::make_unique<BoggleSolver>(trie_);
  BuildNodeTable();
  if (board_[0] != '\0') {
    Run();
  }
  return true;
}

void Session::SetSeededBoard(uint32_t seed, uint32_t number) {
  BoggleBoard board(seed);
  for (uint32_t i = 0; i < number; ++i) {
    board.Shuffle();
  }
  seed_ = seed;
  board_number_ = number;
  board_ = board.GetFlattenedBoard();
  current_step_ = 0;
  Run();
}

void Session::SetBoard(const std::array<char, BOARD_SIZE> &board) {
  board_ = board;
  current_step_ = 0;
  Run();
}

void Session::SetCacheConfig(const CacheConfig &config) {
  cache_config_ = config;
  Run();
}

uint32_t Session::Latency(uint8_t served) const {
  return served < CACHE_LEVELS ? cache_config_.levels[served].latency_cycles
                               : cache_config_.memory_latency_cycles;
}

void Session::Run() {
  if (!solver_ || board_[0] == '\0') {
    return;
  }

  // Solve some other boards first, through the same solver and from the same
  // stack depth, so the cache model starts from a realistic state
  warmup_accesses_.clear();
  {
    BoggleBoard warmup(seed_ ^ WARMUP_SEED_SALT);
    SolveTrace warmup_trace;
    std::vector<std::string_view> scratch;
    for (uint32_t i = 0; i < cache_config_.warmup_boards; ++i) {
      warmup.Shuffle();
      solver_->SolveTraced(warmup.GetFlattenedBoard(), scratch, warmup_trace);
      for (const SolveTrace::Access &access : warmup_trace.Accesses()) {
        warmup_accesses_.emplace_back(access.address, access.size);
      }
    }
  }

  std::vector<std::string_view> expected;
  solver_->SolveInto(board_, expected);
  solver_->SolveTraced(board_, words_, trace_);
  words_match_ = words_ == expected;

  Simulate();
  BuildPhases();
  ResetReplay();
  Seek(std::min(current_step_, trace_.Steps().size() - 1));
}

void Session::Simulate() {
  CacheModel model(cache_config_);
  for (const auto &[address, size] : warmup_accesses_) {
    model.Access(address, size);
  }
  const auto &accesses = trace_.Accesses();
  served_.resize(accesses.size());
  for (size_t i = 0; i < accesses.size(); ++i) {
    served_[i] = model.Access(accesses[i].address, accesses[i].size);
  }
}

void Session::BuildPhases() {
  const auto &steps = trace_.Steps();
  phases_.clear();
  levels_.clear();
  step_phase_.resize(steps.size());
  for (size_t i = 0; i < steps.size(); ++i) {
    const SolveTrace::Step &step = steps[i];
    if (step.kind == StepKind::BeginLevel) {
      levels_.push_back({step.level, step.level_size, 0, 0,
                         static_cast<uint32_t>(i)});
    } else if (step.kind == StepKind::FilterPath && !levels_.empty()) {
      levels_.back().survivors += step.kept ? 1 : 0;
      levels_.back().word_hits += step.is_word ? 1 : 0;
    }
    const int stage = StageOf(step.kind);
    bool same = false;
    if (!phases_.empty()) {
      const Phase &last = phases_.back();
      same = StageOf(last.kind) == stage && last.level == step.level &&
             (stage != 3 || last.pass == step.pass);
    }
    if (!same) {
      phases_.push_back({static_cast<uint32_t>(i), static_cast<uint32_t>(i),
                         step.kind, step.level, step.pass, PhaseLabel(step)});
    }
    phases_.back().last_step = static_cast<uint32_t>(i);
    step_phase_[i] = static_cast<uint32_t>(phases_.size() - 1);
  }
}

void Session::BuildNodeTable() {
  const CompactTrie::Node *nodes = trie_->GetNodesData();
  const size_t count = trie_->GetTotalNodes();
  parent_.assign(count, 0);
  letter_.assign(count, 0);
  for (size_t i = 0; i < count; ++i) {
    uint32_t child = nodes[i].first_child;
    for (uint32_t letters = nodes[i].mask & LETTER_MASK; letters != 0;
         letters &= letters - 1) {
      parent_[child] = static_cast<uint32_t>(i);
      letter_[child] = static_cast<uint8_t>(std::countr_zero(letters));
      ++child;
    }
  }
}

std::vector<uint8_t> Session::NodeLetters(uint32_t node) const {
  std::vector<uint8_t> letters;
  while (node != 0 && node < parent_.size() &&
         letters.size() <= BOARD_SIZE) {
    letters.push_back(letter_[node]);
    node = parent_[node];
  }
  std::reverse(letters.begin(), letters.end());
  return letters;
}

std::string Session::Prefix(uint32_t node) const {
  std::string text;
  for (const uint8_t letter : NodeLetters(node)) {
    text += static_cast<char>('A' + letter);
    if (letter == LETTER_Q) {
      text += 'U';
    }
  }
  return text;
}

int Session::CellFromNeighbours(uint16_t neighbours) {
  for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
    if (NeighbourMask(cell) == neighbours) {
      return static_cast<int>(cell);
    }
  }
  return -1;
}

std::vector<uint8_t> Session::PathCells(uint32_t node, uint16_t allowed,
                                        int last) const {
  const std::vector<uint8_t> letters = NodeLetters(node);
  std::vector<uint8_t> path;
  if (letters.empty() || letters.size() > BOARD_SIZE) {
    return path;
  }

  auto search = [&](this auto &&self, uint32_t cell, uint32_t used) -> bool {
    if (LetterIndex(board_[cell]) != letters[path.size()]) {
      return false;
    }
    path.push_back(static_cast<uint8_t>(cell));
    used |= 1U << cell;
    if (path.size() == letters.size()) {
      if (last < 0 || static_cast<int>(cell) == last) {
        return true;
      }
    } else {
      for (uint32_t next = NeighbourMask(cell) & allowed & ~used; next != 0;
           next &= next - 1) {
        if (self(static_cast<uint32_t>(std::countr_zero(next)), used)) {
          return true;
        }
      }
    }
    path.pop_back();
    return false;
  };

  for (uint32_t start = allowed; start != 0; start &= start - 1) {
    if (search(static_cast<uint32_t>(std::countr_zero(start)), 0U)) {
      return path;
    }
  }
  return {};
}

void Session::ResetReplay() {
  const auto &regions = trace_.Regions();
  shadow_.assign(regions.size(), {});
  stats_.assign(regions.size(), {});
  for (size_t i = 0; i < regions.size(); ++i) {
    if (HasShadow(regions[i].kind)) {
      shadow_[i].assign(regions[i].bytes, 0);
    }
    stats_[i].lines.resize(LineCount(regions[i]));
  }
  totals_ = {};
  applied_ = 0;
}

void Session::ApplyAccesses(size_t end) {
  const auto &accesses = trace_.Accesses();
  for (size_t i = applied_; i < end; ++i) {
    const SolveTrace::Access &access = accesses[i];
    const uint8_t served = served_[i];
    const uint32_t cycles = Latency(served);

    auto count = [&](RegionStats &stats) {
      (access.write ? stats.writes : stats.reads) += 1;
      stats.speculative += access.speculative ? 1 : 0;
      stats.bytes += access.size;
      stats.cycles += cycles;
      stats.served[served] += 1;
    };
    count(totals_);
    if (access.region == SolveTrace::NO_REGION) {
      continue;
    }
    RegionStats &stats = stats_[access.region];
    count(stats);

    if (access.write && !shadow_[access.region].empty()) {
      std::vector<uint8_t> &shadow = shadow_[access.region];
      const size_t bytes = std::min<size_t>(access.size, 16);
      if (access.offset + bytes > shadow.size()) {
        shadow.resize(access.offset + bytes, 0);
      }
      std::memcpy(shadow.data() + access.offset, access.value.data(), bytes);
    }

    // Lines are counted from the region's base as it was when recorded
    const uint64_t base_in_line =
        (access.address - access.offset) % CACHE_LINE_BYTES;
    const uint64_t first = (base_in_line + access.offset) / CACHE_LINE_BYTES;
    const uint64_t last =
        (base_in_line + access.offset + access.size - 1) / CACHE_LINE_BYTES;
    for (uint64_t line = first; line <= last; ++line) {
      if (line >= stats.lines.size()) {
        stats.lines.resize(line + 1);
      }
      LineStat &line_stat = stats.lines[line];
      stats.lines_touched += line_stat.touches == 0 ? 1 : 0;
      line_stat.touches += 1;
      line_stat.served = served;
      line_stat.last_step = access.step;
    }
  }
  applied_ = std::max(applied_, end);
}

void Session::Seek(size_t step) {
  const auto &steps = trace_.Steps();
  if (steps.empty()) {
    return;
  }
  step = std::min(step, steps.size() - 1);
  const size_t end = steps[step].first_access + steps[step].access_count;
  if (end < applied_) {
    ResetReplay();
  }
  ApplyAccesses(end);
  current_step_ = step;
}
