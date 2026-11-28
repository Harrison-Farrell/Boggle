// system includes
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "BoggleSolver/BoggleSolver.h"
#include "Dictionary/CompactTrie.h"
#include "Dictionary/Dictionary.h"

namespace {
/// @brief Print usage information
void PrintHelp() {
  std::cout << "\n--- Boggle Solver Usage ---\n"
            << "Expected:\t"
            << "  <path to dictionary file>" << "\n"
            << "Example:\t"
            << "  SolveBoggle  words.txt\n"
            << "---------------------------\n";
}

/// @brief Shuffles & prints the board. Attemps to find words. Timing the
/// attempt. Printing the found words to standard out.
/// @param solver Reference to the BoggleSolver
/// @param board Reference to the BoggleBoard
void SolveBoard(BoggleSolver &solver, BoggleBoard &board) {
  using namespace std::chrono;

  board.Shuffle();
  board.PrintBoard();

  std::vector<std::string_view> found_words;
  const auto start_time = steady_clock::now();
  solver.SolveInto(board.GetFlattenedBoard(), found_words);
  const auto solve_duration_us =
      duration<double, std::micro>(steady_clock::now() - start_time);

  std::cout << "\nFound " << found_words.size() << " words in "
            << solve_duration_us.count() << " us:\n";
  for (const auto &word : found_words) {
    std::cout << word << "\n";
  }
}

/// @brief Shuffles and solves boards spread over several threads
/// @note Each thread has its own board and solver. They share the trie, which
/// is read-only. The found words are ignored.
/// @param trie The trie shared by every solver
/// @param number_of_boards Total boards to shuffle and solve
/// @param thread_count Number of threads to use
/// @return Elapsed time in seconds
double TimeBoards(const std::shared_ptr<const CompactTrie> &trie,
                  uint32_t number_of_boards, uint32_t thread_count) {
  static constexpr size_t EXPECTED_MAX_WORDS_PER_BOARD = 256;
  using namespace std::chrono;

  const auto start_time = steady_clock::now();

  // Single-thread fast path: run directly on the calling thread with no OS
  // thread spawn/join overhead and no atomic work counter.
  if (thread_count <= 1) {
    BoggleBoard board(std::random_device{}());
    BoggleSolver solver(trie);
    std::vector<std::string_view> found_words;
    found_words.reserve(EXPECTED_MAX_WORDS_PER_BOARD);
    for (uint32_t board_number = 0; board_number < number_of_boards;
         ++board_number) {
      board.Shuffle();
      solver.SolveInto(board.GetFlattenedBoard(), found_words);
    }
    return duration<double>(steady_clock::now() - start_time).count();
  }

  // Draw one OS entropy seed on the calling thread and derive uncorrelated
  // per-worker seeds via golden-ratio spacing + SplitMix64 in BoggleBoard,
  // avoiding N-way contention on std::random_device during thread startup.
  const uint32_t base_seed = std::random_device{}();

  // Cache-line-aligned atomic work counter using single-op guided dynamic
  // chunking: starts at 2,048 boards to halve atomic traffic in the bulk and
  // tapers down to 256 near completion (using the previous fetch_add result so
  // no extra atomic load is issued) to keep hybrid P/E cores balanced.
  alignas(64) std::atomic<uint32_t> next_unclaimed_board{0};

  static constexpr uint32_t MIN_BOARDS_PER_CLAIM = 256;
  static constexpr uint32_t MAX_BOARDS_PER_CLAIM = 2048;
  static constexpr uint32_t CLAIMS_PER_THREAD_TARGET = 4;
  static constexpr uint32_t GOLDEN_RATIO_SEED_SPACING = 0x9e3779b9U;

  auto run_worker = [&trie, &next_unclaimed_board, number_of_boards,
                     thread_count, base_seed](uint32_t worker_id) {
    BoggleBoard board(base_seed + (worker_id * GOLDEN_RATIO_SEED_SPACING));
    BoggleSolver solver(trie);
    std::vector<std::string_view> found_words;
    found_words.reserve(EXPECTED_MAX_WORDS_PER_BOARD);

    // End of this worker's last claim: a lower bound on how many boards all
    // workers have claimed, used to shrink claims near the end
    uint32_t boards_claimed_lower_bound = 0;
    while (true) {
      const uint32_t boards_remaining_estimate =
          boards_claimed_lower_bound < number_of_boards
              ? number_of_boards - boards_claimed_lower_bound
              : 0U;
      const uint32_t boards_to_claim = std::clamp(
          boards_remaining_estimate / (thread_count * CLAIMS_PER_THREAD_TARGET),
          MIN_BOARDS_PER_CLAIM, MAX_BOARDS_PER_CLAIM);
      const uint32_t first_claimed_board = next_unclaimed_board.fetch_add(
          boards_to_claim, std::memory_order_relaxed);
      if (first_claimed_board >= number_of_boards) {
        break;
      }
      const uint32_t end_of_claim =
          std::min(first_claimed_board + boards_to_claim, number_of_boards);
      for (uint32_t board_number = first_claimed_board;
           board_number < end_of_claim; ++board_number) {
        board.Shuffle();
        solver.SolveInto(board.GetFlattenedBoard(), found_words);
      }
      boards_claimed_lower_bound = end_of_claim;
    }
  };

  {
    // Spawn thread_count - 1 background threads and run worker 0 directly on
    // the calling thread so the main thread contributes immediately.
    std::vector<std::jthread> background_workers;
    background_workers.reserve(thread_count - 1);
    for (uint32_t worker_id = 1; worker_id < thread_count; ++worker_id) {
      background_workers.emplace_back(run_worker, worker_id);
    }
    run_worker(0);
  } // std::jthread joins on destruction
  return duration<double>(steady_clock::now() - start_time).count();
}

/// @brief Attempts to solve one million boards, first on one thread and then
/// on every hardware thread. Prints the time taken.
/// @note The board is shuffled between each solve. The found words are ignored.
/// @param trie The trie built from the dictionary
void SolveOneMillionBoards(const std::shared_ptr<const CompactTrie> &trie) {
  constexpr uint32_t number_of_boards = 1000000;
  const uint32_t thread_count =
      std::max(1U, std::thread::hardware_concurrency());

  std::cout << "\n----------------------------------------------------------\n"
            << "Timing how long it takes to solve 1 million random boards:\n"
            << "NOTE: This time includes the shuffling of the board\n"
            << "It shouldn't take too long... ... ...\n\n";

  const auto print_timing = [](const char *run_label, double elapsed_seconds) {
    constexpr double MICROSECONDS_PER_SECOND = 1e6;
    std::cout << run_label << ": solved " << number_of_boards << " boards in "
              << elapsed_seconds << " s, average "
              << elapsed_seconds / number_of_boards * MICROSECONDS_PER_SECOND
              << " us per board to shuffle & solve\n";
  };

  const double single_thread_seconds = TimeBoards(trie, number_of_boards, 1);
  print_timing("1 thread  ", single_thread_seconds);

  const double all_threads_seconds =
      TimeBoards(trie, number_of_boards, thread_count);
  const std::string all_threads_label =
      std::to_string(thread_count) + " threads";
  print_timing(all_threads_label.c_str(), all_threads_seconds);

  std::cout << "Speed-up from threads: "
            << single_thread_seconds / all_threads_seconds << "x\n\n";
}

} // namespace

int main(int argc, char *argv[]) {
  if (argc != 2) {
    std::cerr << "Error: Invalid number of arguments provided.\n";
    PrintHelp();
    return 1;
  }

  const std::string dictionary_file_path = argv[1];

  std::cout << "Building Dictionary from: " << dictionary_file_path << "...\n";
  auto dictionary = ReadWordsFromFile(dictionary_file_path);

  if (dictionary == nullptr) {
    std::cerr << "Critical Error: Failed to construct the Dictionary from "
                 "the provided file.\n";
    return 1;
  }

  std::cout << "Successfully loaded dictionary into the Dictionary!\n";
  std::cout << "\nSolving the following board:\n";

  const auto trie = BoggleSolver::BuildTrie(dictionary);
  BoggleBoard board;
  BoggleSolver solver(trie);

  SolveBoard(solver, board);

  SolveOneMillionBoards(trie);

  return 0;
}
