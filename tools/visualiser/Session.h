#ifndef VISUALISER_SESSION_H
#define VISUALISER_SESSION_H

// system includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "BoggleSolver/BoggleSolver.h"
#include "BoggleSolver/SolveTrace.h"
#include "CacheModel.h"
#include "Dictionary/CompactTrie.h"
#include "Dictionary/Dictionary.h"

/// @brief Use of one cache line of a region, up to the current step
struct LineStat {
  uint32_t touches = 0;
  uint32_t last_step = 0;
  uint8_t served = 0; // level that served the latest access
};

/// @brief Traffic to one region, up to the current step
struct RegionStats {
  uint64_t reads = 0;
  uint64_t writes = 0;
  uint64_t speculative = 0;
  uint64_t bytes = 0;
  uint64_t cycles = 0;
  std::array<uint64_t, CACHE_LEVELS + 1> served{};
  uint32_t lines_touched = 0;
  std::vector<LineStat> lines;
};

/// @brief A run of consecutive steps of the same stage, for navigation
struct Phase {
  uint32_t first_step = 0;
  uint32_t last_step = 0;
  SolveTrace::StepKind kind = SolveTrace::StepKind::PrepareLetters;
  uint8_t level = 0;
  uint8_t pass = 0;
  std::string label;
};

/// @brief Path counts for one level of the search
struct LevelSummary {
  uint8_t level = 0;      // cells per path
  uint32_t paths = 0;     // paths filtered in Phase A
  uint32_t survivors = 0; // paths with a cell left to extend into
  uint32_t word_hits = 0; // paths that end a word
  uint32_t first_step = 0;
};

/// @brief One dictionary, one board and the trace of solving it
class Session {
public:
  /// @brief Loads a word list and builds the trie and solver
  /// @return False if the file could not be read
  bool LoadDictionary(const std::string &path);

  /// @brief Solves a board built from a seed: board 0 is the board a
  /// BoggleBoard(seed) starts with, board n follows n shuffles
  void SetSeededBoard(uint32_t seed, uint32_t number);

  /// @brief Solves a board given as 16 letters
  void SetBoard(const std::array<char, BOARD_SIZE> &board);

  /// @brief Changes the cache model and solves the board again
  void SetCacheConfig(const CacheConfig &config);

  /// @brief Moves replay to the end of a step
  void Seek(size_t step);

  // ---- State for the panels ------------------------------------------------

  bool HasTrace() const { return !trace_.Steps().empty(); }
  const SolveTrace &Trace() const { return trace_; }
  const std::vector<SolveTrace::Step> &Steps() const { return trace_.Steps(); }
  size_t CurrentStep() const { return current_step_; }
  const SolveTrace::Step &Current() const { return Steps()[current_step_]; }

  const std::string &DictionaryPath() const { return dictionary_path_; }
  size_t DictionaryWords() const { return trie_ ? trie_->GetTotalWords() : 0; }
  const CompactTrie *Trie() const { return trie_.get(); }
  const std::array<char, BOARD_SIZE> &Board() const { return board_; }
  uint32_t Seed() const { return seed_; }
  uint32_t BoardNumber() const { return board_number_; }

  const std::vector<std::string_view> &Words() const { return words_; }
  bool WordsMatchUntraced() const { return words_match_; }

  const CacheConfig &Cache() const { return cache_config_; }
  /// @brief Level that served each access of the trace
  const std::vector<uint8_t> &Served() const { return served_; }
  uint32_t Latency(uint8_t served) const;

  const std::vector<RegionStats> &Stats() const { return stats_; }
  const RegionStats &Totals() const { return totals_; }
  const std::vector<Phase> &Phases() const { return phases_; }
  size_t PhaseOf(size_t step) const { return step_phase_[step]; }
  const std::vector<LevelSummary> &Levels() const { return levels_; }

  /// @brief Parent of a trie node (the root is its own parent)
  uint32_t ParentOf(uint32_t node) const {
    return node < parent_.size() ? parent_[node] : 0;
  }

  /// @brief Bytes of a writable region as of the current step
  const std::vector<uint8_t> &Shadow(uint16_t region) const {
    return shadow_[region];
  }

  /// @brief The letters spelled by the path to a trie node ("QU" for Q)
  std::string Prefix(uint32_t node) const;

  /// @brief Letter indices along the path to a trie node (Q is one letter)
  std::vector<uint8_t> NodeLetters(uint32_t node) const;

  /// @brief Finds the order of cells for a path
  /// @param node Trie node the path spells
  /// @param allowed Cells the path may use (its visited mask, if known)
  /// @param last Cell the path must end on, or -1 for any
  /// @return Cells in order, or empty if none match
  std::vector<uint8_t> PathCells(uint32_t node, uint16_t allowed,
                                 int last) const;

  /// @brief Cell whose neighbour mask this is, or -1
  static int CellFromNeighbours(uint16_t neighbours);

private:
  void Run();
  void Simulate();
  void BuildPhases();
  void BuildNodeTable();
  void ResetReplay();
  void ApplyAccesses(size_t end);

  std::string dictionary_path_;
  std::shared_ptr<Dictionary> dictionary_;
  std::shared_ptr<const CompactTrie> trie_;
  std::unique_ptr<BoggleSolver> solver_;

  std::array<char, BOARD_SIZE> board_{};
  uint32_t seed_ = 1;
  uint32_t board_number_ = 0;

  SolveTrace trace_;
  std::vector<std::string_view> words_;
  bool words_match_ = false;

  CacheConfig cache_config_ = DetectHostCaches({});
  std::vector<std::pair<uint64_t, uint32_t>> warmup_accesses_;
  std::vector<uint8_t> served_;

  // Trie node parents, for spelling prefixes
  std::vector<uint32_t> parent_;
  std::vector<uint8_t> letter_;

  std::vector<Phase> phases_;
  std::vector<uint32_t> step_phase_;
  std::vector<LevelSummary> levels_;

  // Replay state
  size_t current_step_ = 0;
  size_t applied_ = 0; // accesses replayed so far
  std::vector<std::vector<uint8_t>> shadow_;
  std::vector<RegionStats> stats_;
  RegionStats totals_;
};

#endif // VISUALISER_SESSION_H
