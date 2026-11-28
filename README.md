| Windows Build | Linux Build |
|:---:|:---:|
| [![Clang 22, Windows](https://github.com/Harrison-Farrell/Boggle/actions/workflows/windows_build.yml/badge.svg)](https://github.com/Harrison-Farrell/Boggle/actions/workflows/windows_build.yml) | [![Clang 22, Linux](https://github.com/Harrison-Farrell/Boggle/actions/workflows/linux_build.yml/badge.svg)](https://github.com/Harrison-Farrell/Boggle/actions/workflows/linux_build.yml) |

# Boggle

A C++23 Boggle solver focused on fast word search on a standard 4×4 board. It loads a word list, finds valid words, and measures throughput over one million random boards.

The solver combines an immutable compact trie with a search that extends all paths one cell at a time. It supports owned string results or reusable buffers of word views, and multiple worker threads can share one trie. Boards can be seeded for reproducible runs.

The [recorded benchmarks](#performance) show these cumulative gains by workload.

| Workload | Baseline → optimized | Speedup |
|:---|:---|:---|
| Fixed-board solve, 2,000-word list, through Round 10 | 11,571 → 293 ns | **39.5× faster (97.5% less time)** |
| Shuffle and solve one million boards, 2,000-word list, through Round 2 | 4.61 → 0.13 s | **35.5× faster (97.2% less time)** |
| Shuffle and solve one million boards, 138,735-word list, through Round 2 | 19.8 → 0.50 s | **39.6× faster (97.5% less time)** |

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

## Documentation

- [Boggle Solver, Line by Line](<docs/Boggle Solver, Line by Line.pdf>)
- [Solving Boggle in 293 nanoseconds](<docs/Solving Boggle in 293 nanoseconds.pdf>)

## Performance

Recorded cumulative performance gains include:

| Workload | Before → after | Total gain |
|:---|:---|:---|
| Original fixed-board solve, steps 1–13 | 11,571 → 1,051 ns | **90.9% less time; 11.0× faster** |
| Original fixed-board solve, through Round 9, 2,000-word list | 11,571 → 341 ns | **97.1% less time; 33.9× faster** |
| Original fixed-board solve, through Round 10, 2,000-word list | 11,571 → 293 ns | **97.5% less time; 39.5× faster** |
| Million-board shuffle and solve, through Round 2, 2,000-word list | 4.61 → 0.13 s | **97.2% less time; 35.5× faster** |
| Million-board shuffle and solve, through Round 2, 138,735-word list | 19.8 → 0.50 s | **97.5% less time; 39.6× faster** |
| Million-board shuffle and solve, Round 8 → Round 9, 2,000-word list (1 / 32 threads) | 0.941 → 0.593 s / 0.0979 → 0.0471 s | **37.0% / 51.9% less time; 1.59× / 2.08× faster** |
| Million-board shuffle and solve, Round 8 → Round 9, 138,735-word list (1 / 32 threads) | 3.628 → 2.638 s / 0.3041 → 0.1890 s | **27.3% / 37.8% less time; 1.38× / 1.61× faster** |
| Million-board shuffle and solve, Round 9 → Round 10, 2,000-word list (1 / 32 threads) | 0.584 → 0.328 s / 0.0605 → 0.0400 s | **43.9% / 33.9% less time; 1.78× / 1.51× faster** |
| Million-board shuffle and solve, Round 9 → Round 10, 138,735-word list (1 / 32 threads) | 2.656 → 1.212 s / 0.2146 → 0.1118 s | **54.4% / 47.9% less time; 2.19× / 1.92× faster** |
| Varied-board solve with reused word views, Rounds 6–8, 2,000-word list | 1,183 → 804 ns | **32.0% less time; 1.47× faster** |
| Varied-board solve with reused word views, Rounds 6–8, 138,735-word list | 5,818 → 3,579 ns | **38.5% less time; 1.63× faster** |
| Varied-board solve with reused word views, Round 8 → Round 9, 2,000-word list | 817 → 540 ns | **33.9% less time; 1.51× faster** |
| Varied-board solve with reused word views, Round 8 → Round 9, 138,735-word list | 3,503 → 2,609 ns | **25.5% less time; 1.34× faster** |
| Varied-board solve with reused word views, Round 9 → Round 10, 2,000-word list | 582 → 335 ns | **42.5% less time; 1.74× faster** |
| Varied-board solve with reused word views, Round 9 → Round 10, 138,735-word list | 2,774 → 1,277 ns | **54.0% less time; 2.17× faster** |

These comparisons cover different stages and workloads: the million-board gains include multithreading, while the varied-board figures measure single-thread solving. They cannot be combined into one overall speed-up.

### Round 11

Each search path now stores its neighbor mask in the existing 64-bit state, removing a lookup during path filtering. Compact trie construction writes each word directly into its final buffer using the length and parent links already collected during traversal.

Single-threaded Windows Release benchmarks used Clang 23.1.4 and an Intel Core i9-13900K. The varied-board benchmark cycled through 4,096 boards generated with seed `2024`, and the shuffle-and-solve benchmark shuffled before every solve using the same seed. The table shows the median paired reduction in wall time across four pairs with six repetitions per run and alternating run order.

| Workload | 2,000-word list | 138,735-word list |
|:---|---:|---:|
| Varied-board solve, reused views | 6.4% | 3.6% |
| Shuffle and solve, reused views | 11.6% | 8.2% |
| Build compact trie from a loaded dictionary | 29.1% | 14.7% |

The original fixed-board benchmark took 1.6% longer with the 2,000-word list. Both result APIs matched the baseline word sets and order across 8,192 board and dictionary combinations.

### Proposed optimization review

Single-threaded Release benchmarks on Windows with Clang 23.1.4 and an Intel Core i9-13900K used both bundled word lists. The solve benchmark cycled through 4,096 boards generated with seed `2024`. The shuffle-and-solve benchmark used the same seed and shuffled before every solve. Each comparison alternated baseline and candidate run order over four pairs, with six repetitions per run. The table reports the median of the paired wall-time changes. A negative value means the candidate took less time.

| Proposal | Varied-board solve, reused views (2,000 / 138,735 words) | Shuffle and solve, reused views (2,000 / 138,735 words) | Decision |
|:---|---:|---:|:---|
| Hybrid depth-3 subtrees | +0.9% / +4.3% | −0.3% / +1.9% | Skipped. The large-list solve slowed, and small-list trie construction took 60.7% longer. |
| Fused depth-2 seeding | +4.3% / −2.7% | −2.7% / −1.9% | Skipped. Shuffle and solve improved on both lists, while both small-list solve benchmarks slowed by over 4%. |
| Unary tail compression | +69.8% / +66.0% | +56.0% / +62.6% | Skipped. The lists used 57% and 44% fewer trie nodes, respectively, and both took substantially longer to solve. |

All three candidates returned the same word sets as the baseline across 8,192 solves. The fused-seeding candidate included a buffer-capacity fix for repeated solves. The unary-tail candidate used a corrected test board and changed the order of some words that used the same number of cells.

## License

See [LICENSE](LICENSE).
