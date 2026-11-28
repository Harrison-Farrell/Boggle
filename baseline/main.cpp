#include "baseline/BoggleSolver/BoggleSolver.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

void PrintHelp() {
  std::cout << "\n--- Boggle Solver Usage ---\n"
            << "Expected:\t  <path to dictionary file>\n"
            << "Example:\t  SolveBoggle  words.txt\n"
            << "---------------------------\n";
}

std::optional<baseline::Dictionary> LoadDictionary(const std::string &path) {
  std::ifstream input(path);
  if (!input) {
    std::cerr << "Error: Could not open file " << path << '\n';
    return std::nullopt;
  }

  try {
    return baseline::Dictionary(input);
  } catch (const std::invalid_argument &error) {
    std::cerr << "Error: Failed to insert word " << error.what()
              << " into the trie tree.\n";
  } catch (const std::runtime_error &error) {
    std::cerr << error.what() << '\n';
  }
  return std::nullopt;
}

void SolveBoard(const baseline::Dictionary &dictionary) {
  std::mt19937 random(std::random_device{}());
  const auto board = baseline::RollBoard(random);

  std::cout << "\n----- Boggle Board -----\n";
  for (const auto &row : board) {
    for (char tile : row) {
      std::cout << "[ " << tile << " ] ";
    }
    std::cout << '\n';
  }
  std::cout << "------------------------\n";

  const auto start = Clock::now();
  const auto words = baseline::Solve(board, dictionary);
  const std::chrono::duration<double, std::micro> elapsed =
      Clock::now() - start;
  std::cout << "\nFound " << words.size() << " words in " << elapsed.count()
            << " us:\n";
  for (const auto &word : words) {
    std::cout << word << '\n';
  }
}

double TimeBoards(const baseline::Dictionary &dictionary, unsigned board_count,
                  unsigned thread_count) {
  const auto start = Clock::now();
  const auto seed = std::random_device{}();
  const auto solve_boards = [&](unsigned worker) {
    std::mt19937 random(seed + worker);
    for (unsigned i = worker; i < board_count; i += thread_count) {
      baseline::Solve(baseline::RollBoard(random), dictionary);
    }
  };

  {
    std::vector<std::jthread> workers;
    for (unsigned worker = 1; worker < thread_count; ++worker) {
      workers.emplace_back(solve_boards, worker);
    }
    solve_boards(0);
  }
  return std::chrono::duration<double>(Clock::now() - start).count();
}

void SolveOneMillionBoards(const baseline::Dictionary &dictionary) {
  constexpr unsigned board_count = 1'000'000;
  const unsigned thread_count =
      std::max(1U, std::thread::hardware_concurrency());

  std::cout << "\n----------------------------------------------------------\n"
            << "Timing how long it takes to solve 1 million random boards:\n"
            << "NOTE: This time includes the shuffling of the board\n"
            << "It shouldn't take too long... ... ...\n\n"
            << std::flush;

  const auto report = [](const std::string &label, double seconds) {
    std::cout << label << ": solved " << board_count << " boards in " << seconds
              << " s, average " << seconds / board_count * 1e6
              << " us per board to shuffle & solve\n"
              << std::flush;
  };

  const double single_seconds = TimeBoards(dictionary, board_count, 1);
  report("1 thread  ", single_seconds);
  const double multi_seconds =
      TimeBoards(dictionary, board_count, thread_count);
  report(std::to_string(thread_count) + " threads", multi_seconds);
  std::cout << "Speed-up from threads: " << single_seconds / multi_seconds
            << "x\n\n";
}

} // namespace

int main(int argc, char *argv[]) {
  if (argc != 2) {
    std::cerr << "Error: Invalid number of arguments provided.\n";
    PrintHelp();
    return 1;
  }

  const std::string path = argv[1];
  std::cout << "Building Dictionary from: " << path << "...\n";
  const auto dictionary = LoadDictionary(path);
  if (!dictionary) {
    std::cerr << "Critical Error: Failed to construct the Dictionary from "
                 "the provided file.\n";
    return 1;
  }

  std::cout << "Successfully loaded dictionary into the Dictionary!\n";
  std::cout << "\nSolving the following board:\n";
  SolveBoard(*dictionary);
  SolveOneMillionBoards(*dictionary);
}
