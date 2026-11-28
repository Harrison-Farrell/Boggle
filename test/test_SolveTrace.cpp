// system includes
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// external includes
#include <gtest/gtest.h>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "BoggleSolver/BoggleSolver.h"
#include "BoggleSolver/SolveTrace.h"
#include "Dictionary/Dictionary.h"

namespace {
using Step = SolveTrace::Step;
using StepKind = SolveTrace::StepKind;

constexpr uint32_t BOARD_SEED = 7;
constexpr size_t BOARDS_PER_DICTIONARY = 200;

std::string ResourcePath(const char *file) {
  return std::string(BOGGLE_RESOURCES_DIR) + "/" + file;
}

size_t CountSteps(const SolveTrace &trace, StepKind kind) {
  size_t count = 0;
  for (const Step &step : trace.Steps()) {
    count += step.kind == kind ? 1 : 0;
  }
  return count;
}

// Checks the bookkeeping that the visualiser relies on
void ExpectConsistentTrace(const SolveTrace &trace,
                           const std::vector<std::string_view> &words) {
  ASSERT_FALSE(trace.Steps().empty());
  EXPECT_EQ(trace.Steps().front().kind, StepKind::PrepareLetters);

  // A 4x4 board has 84 directed edges, and seeding visits each once
  EXPECT_EQ(CountSteps(trace, StepKind::SeedEdge), 84U);

  // Every access lands in a known region and belongs to its step
  for (const SolveTrace::Access &access : trace.Accesses()) {
    ASSERT_NE(access.region, SolveTrace::NO_REGION)
        << "untracked address in step " << access.step;
    const Step &step = trace.Steps()[access.step];
    const auto index =
        static_cast<uint32_t>(&access - trace.Accesses().data());
    EXPECT_GE(index, step.first_access);
    EXPECT_LT(index, step.first_access + step.access_count);
  }

  // Each level filters every path it was given, and the paths the expand
  // passes write are exactly the next level's paths
  size_t filtered = 0;
  size_t expanded = 0;
  size_t level_size = 0;
  bool in_level = false;
  for (const Step &step : trace.Steps()) {
    if (step.kind == StepKind::BeginLevel) {
      if (in_level) {
        EXPECT_EQ(filtered, level_size);
        EXPECT_EQ(expanded, step.level_size);
      }
      in_level = true;
      level_size = step.level_size;
      filtered = 0;
      expanded = 0;
    } else if (step.kind == StepKind::FilterPath) {
      ++filtered;
    } else if (step.kind == StepKind::ExpandEntry) {
      expanded += step.emitted;
    }
  }
  EXPECT_EQ(filtered, level_size);
  EXPECT_EQ(expanded, 0U) << "the last level must produce no paths";

  size_t word_hits = 0;
  for (const Step &step : trace.Steps()) {
    word_hits += step.kind == StepKind::FilterPath && step.is_word ? 1 : 0;
  }
  EXPECT_EQ(CountSteps(trace, StepKind::DedupCandidate), word_hits);
  EXPECT_EQ(CountSteps(trace, StepKind::EmitWord), words.size());
  EXPECT_EQ(CountSteps(trace, StepKind::ClearFoundBits), words.size());
}

void ExpectTracedMatchesUntraced(const char *dictionary_file) {
  auto dictionary = ReadWordsFromFile(ResourcePath(dictionary_file));
  ASSERT_NE(dictionary, nullptr) << dictionary_file;
  BoggleSolver solver(dictionary);
  BoggleBoard board(BOARD_SEED);

  std::vector<std::string_view> expected;
  std::vector<std::string_view> traced;
  SolveTrace trace;
  for (size_t i = 0; i < BOARDS_PER_DICTIONARY; ++i) {
    board.Shuffle();
    const auto letters = board.GetFlattenedBoard();
    solver.SolveInto(letters, expected);
    solver.SolveTraced(letters, traced, trace);
    ASSERT_EQ(traced, expected) << "board " << i;
    ExpectConsistentTrace(trace, traced);
    if (::testing::Test::HasFailure()) {
      return;
    }
  }
}
} // namespace

TEST(SolveTrace, TracedSolveMatchesSolveIntoOnSmallDictionary) {
  ExpectTracedMatchesUntraced("basic_english_words_2000.txt");
}

TEST(SolveTrace, TracedSolveMatchesSolveIntoOnLargeDictionary) {
  ExpectTracedMatchesUntraced("boggle_words_138735.txt");
}

TEST(SolveTrace, UntracedSolveAfterTracedSolveIsUnchanged) {
  auto dictionary =
      ReadWordsFromFile(ResourcePath("basic_english_words_2000.txt"));
  ASSERT_NE(dictionary, nullptr);
  BoggleSolver solver(dictionary);
  BoggleBoard board(BOARD_SEED);
  const auto letters = board.GetFlattenedBoard();

  std::vector<std::string_view> before;
  solver.SolveInto(letters, before);
  std::vector<std::string_view> traced;
  SolveTrace trace;
  solver.SolveTraced(letters, traced, trace);
  std::vector<std::string_view> after;
  solver.SolveInto(letters, after);

  EXPECT_EQ(after, before);
}
