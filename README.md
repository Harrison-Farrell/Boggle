| Windows Build | Linux Build |
|:---:|:---:|
| [![Clang 22, Windows](https://github.com/Harrison-Farrell/Boggle/actions/workflows/windows_build.yml/badge.svg)](https://github.com/Harrison-Farrell/Boggle/actions/workflows/windows_build.yml) | [![Clang 22, Linux](https://github.com/Harrison-Farrell/Boggle/actions/workflows/linux_build.yml/badge.svg)](https://github.com/Harrison-Farrell/Boggle/actions/workflows/linux_build.yml) |

# Boggle

A C++23 Boggle solver focused on fast word search on a standard 4×4 board. It loads a word list, finds valid words, and measures throughput over one million random boards.

The solver combines an immutable compact trie with a search that extends all paths one cell at a time. It supports owned string results or reusable buffers of word views, and multiple worker threads can share one trie. Boards can be seeded for reproducible runs.

The table compares the [textbook baseline](#textbook-baseline) with the main application. Each run shuffles and solves one million random boards, first on one thread and then on 32 threads. Both are Release builds run on the same Windows machine. The [recorded benchmarks](#performance) break the gains down by optimization round.

| Word list | Threads | Baseline → optimized | Speedup |
|:---|:---:|:---|:---|
| `basic_english_words_850.txt` | 1 | 10.83 → 0.261 s | **41.5× faster (97.6% less time)** |
| `basic_english_words_850.txt` | 32 | 0.565 → 0.0278 s | **20.3× faster (95.1% less time)** |
| `basic_english_words_2000.txt` | 1 | 15.99 → 0.356 s | **45.0× faster (97.8% less time)** |
| `basic_english_words_2000.txt` | 32 | 0.879 → 0.0265 s | **33.1× faster (97.0% less time)** |
| `doublet_words_5557.txt` | 1 | 28.34 → 0.518 s | **54.7× faster (98.2% less time)** |
| `doublet_words_5557.txt` | 32 | 1.617 → 0.0330 s | **49.0× faster (98.0% less time)** |
| `boggle_words_138735.txt` | 1 | 136.06 → 1.133 s | **120.1× faster (99.2% less time)** |
| `boggle_words_138735.txt` | 32 | 5.292 → 0.0784 s | **67.5× faster (98.5% less time)** |

## How it works

```text
Word list --> Dictionary --> Shared read-only CompactTrie
                                          |
                                          v
4x4 board --> Cell masks --> Breadth-first prefix search
                                          |
                                          v
                              Deduplicate matching words
                                          |
                                          v
                             Owned strings or word views
```

The solver starts from adjacent cells that form a dictionary prefix. It extends paths one cell at a time, discarding moves to cells already used on that path and prefixes absent from the trie. It reports each word once, even when multiple paths spell it.

For batches of random boards, each worker shuffles and solves boards with its own search buffers. All workers share the same read-only trie.

## Get started

You need CMake 3.31.6 or newer, Git, and Clang with the required C++23 features. CI uses Clang 22. CMake uses Git to fetch GoogleTest and Google Benchmark on the first configure.

Run the commands for your platform from the repository root. The Release build compiles the application, unit tests, and benchmarks. The application displays a solved board and runs single-threaded and multithreaded throughput challenges. Run the benchmarks from their output directory so they can find the two dictionaries copied there during the build.

### Windows (PowerShell)

Use a Visual Studio Developer PowerShell with the C++ toolchain, Clang, and Ninja on `PATH`.

```powershell
# Configure and build all targets
cmake --preset windows-release -DBUILD_TESTS=ON -DBUILD_BENCHMARKS=ON
cmake --build --preset windows-release-build

# Run the application with the bundled 2,000-word dictionary
.\build\bin\app\Release\SolveBoggleBoard_Release.exe .\resources\basic_english_words_2000.txt

# Run the unit tests
ctest --test-dir build -C Release --output-on-failure

# Run the benchmarks
Push-Location .\build\bin\benchmark\Release
.\bm_BoggleSolver_Release.exe
Pop-Location
```

### Linux

```bash
# Configure and build all targets
cmake --preset linux-release -DBUILD_TESTS=ON -DBUILD_BENCHMARKS=ON
cmake --build --preset linux-release-build

# Run the application with the bundled 2,000-word dictionary
./build/bin/app/SolveBoggleBoard_Release ./resources/basic_english_words_2000.txt

# Run the unit tests
ctest --test-dir build -C Release --output-on-failure

# Run the benchmarks
(cd build/bin/benchmark && ./bm_BoggleSolver_Release)
```

### Textbook baseline

The `baseline/` directory mirrors the board, dictionary, and solver layout in `src/`. The baseline uses only the C++ standard library. It searches from each tile with recursive depth-first search, uses a visited grid to prevent tile reuse, and stops when the current string is absent from the dictionary's prefix set.

After configuring for your platform, build the `SolveBoggleBoardBaseline` target. Like the main application, it displays and times one solved board, then times shuffling and solving one million boards on one thread and again using all available hardware threads.

```powershell
# Windows
cmake --build build --config Release --target SolveBoggleBoardBaseline
.\build\bin\app\Release\SolveBoggleBoardBaseline.exe .\resources\basic_english_words_2000.txt
```

```bash
# Linux
cmake --build build --target SolveBoggleBoardBaseline
./build/bin/app/SolveBoggleBoardBaseline ./resources/basic_english_words_2000.txt
```

### Solver visualiser

The visualiser steps through one solve and shows what each step does to the board, the solver's buffers, and memory. It is a Dear ImGui app that CMake fetches with GLFW when you turn on `BUILD_VISUALISER`. The option is off by default.

The trace comes from the benchmarked search code itself. `BoggleSolver::SolveTraced()` runs the same `SolveImpl` as `SolveInto()`, with recording hooks compiled in. `Solve()` and `SolveInto()` compile those hooks out, so their speed is unchanged. The `test_SolveTrace` tests check that a traced solve returns the same words as `SolveInto()`.

| Panel | Shows |
|:---|:---|
| Board | The path being filtered or extended, its neighbours, the cells it can extend into, and the letters the trie node accepts |
| Step | What the step does, the source-level operations it performs, every load and store with its cache-line set, and the 16 SSSE3 lanes of `matching_cells()` |
| Queues | `level_`, `active_`, `next_level_`, and `found_word_nodes_` as they are at this step, including branchless stores to slots that are then reused |
| Memory | Loads, stores, and cache hits for each buffer, and a map of its 64-byte lines coloured by the cache level that served them |
| Cache model | Size, associativity, and latency of each simulated level, read from this machine where the OS reports them |
| Timeline | Every phase of the solve (drag to scrub), and paths filtered, surviving, and ending a word at each level |

The cache figures come from a model, not from hardware counters. Each recorded access goes through a least-recently-used L1, L2, and L3, after a few other boards have warmed them. The model has no prefetcher and charges every miss its full latency, so it shows where data lives rather than exact timings.

Use a Release build: without SSSE3, the solver uses a scalar filter whose table reads are not traced. On Linux, GLFW also needs the X11 or Wayland development packages.

```powershell
# Windows
cmake --preset windows-release -DBUILD_VISUALISER=ON
cmake --build --preset windows-release-build --target BoggleVisualiser
.\build\bin\visualiser\Release\BoggleVisualiser_Release.exe
```

```bash
# Linux
cmake --preset linux-release -DBUILD_VISUALISER=ON
cmake --build --preset linux-release-build --target BoggleVisualiser
./build/bin/visualiser/BoggleVisualiser_Release
```

The optional arguments are a dictionary file, a board seed, and a step to open at, for example `BoggleVisualiser_Release.exe resources/boggle_words_138735.txt 1 900`. Step with the arrow keys, jump between phases with Up and Down, go to the next word hit with W, and play or pause with Space.

[Inside One Solve](<docs/Inside One Solve.pdf>) explains the tool in depth: how the trace is recorded and replayed, how the cache model works, every panel, and worked examples.

## Documentation

- [Boggle Solver, Line by Line](<docs/Boggle Solver, Line by Line.pdf>)
- [Solving Boggle in 293 nanoseconds](<docs/Solving Boggle in 293 nanoseconds.pdf>)
- [Boggle by the Book](<docs/Boggle by the Book.pdf>)
- [Inside One Solve](<docs/Inside One Solve.pdf>): an in-depth guide to the solver visualiser

### Attempted Design Optimizations

The solve benchmark cycled through 4,096 boards generated with seed `2024`. The shuffle-and-solve benchmark used the same seed and shuffled before every solve. Each comparison alternated baseline and candidate run order over four pairs, with six repetitions per run. The table reports the median of the paired wall-time changes. A negative value means the candidate took less time.

| Proposal | Varied-board solve, reused views (2,000 / 138,735 words) | Shuffle and solve, reused views (2,000 / 138,735 words) | Decision |
|:---|---:|---:|:---|
| Hybrid depth-3 subtrees | +0.9% / +4.3% | −0.3% / +1.9% | Skipped. The large-list solve slowed, and small-list trie construction took 60.7% longer. |
| Fused depth-2 seeding | +4.3% / −2.7% | −2.7% / −1.9% | Skipped. Shuffle and solve improved on both lists, while both small-list solve benchmarks slowed by over 4%. |
| Unary tail compression | +69.8% / +66.0% | +56.0% / +62.6% | Skipped. The lists used 57% and 44% fewer trie nodes, respectively, and both took substantially longer to solve. |

All three candidates returned the same word sets as the baseline across 8,192 solves. The fused-seeding candidate included a buffer-capacity fix for repeated solves. The unary-tail candidate used a corrected test board and changed the order of some words that used the same number of cells.

## License

See [LICENSE](LICENSE).
