#ifndef CACHE_MODEL_H
#define CACHE_MODEL_H

// system includes
#include <array>
#include <cstdint>
#include <vector>

/// @brief Number of cache levels the model simulates
constexpr uint32_t CACHE_LEVELS = 3;

/// @brief Index used for "served from main memory"
constexpr uint8_t SERVED_BY_MEMORY = CACHE_LEVELS;

/// @brief Bytes per cache line
constexpr uint32_t CACHE_LINE_BYTES = 64;

/// @brief Size, associativity and load latency of one cache level
struct CacheLevelConfig {
  uint32_t size_kb = 0;
  uint32_t ways = 0;
  uint32_t latency_cycles = 0;
};

/// @brief The simulated hierarchy and how many boards warm it first
struct CacheConfig {
  // Defaults resemble a current desktop core. DetectHostCaches() replaces the
  // sizes and associativity with this machine's; latencies are typical
  // values, since they cannot be queried.
  std::array<CacheLevelConfig, CACHE_LEVELS> levels{{
      {32, 8, 4},
      {1024, 8, 14},
      {32768, 16, 50},
  }};
  uint32_t memory_latency_cycles = 300;
  // Boards solved before the traced one, so the caches hold what a long run
  // of solves leaves behind rather than starting empty
  uint32_t warmup_boards = 8;
  bool detected = false;
};

/// @brief Reads this machine's data cache sizes and associativity
/// @param config Starting values; fields the OS does not report are kept
/// @return The config with detected values filled in
CacheConfig DetectHostCaches(CacheConfig config);

/// @brief Set-associative, least-recently-used cache hierarchy
/// @details Every access allocates the line in each level it missed
/// (write-allocate, non-inclusive). There is no prefetcher and no
/// out-of-order overlap, so misses on real hardware can be cheaper than the
/// model shows.
class CacheModel {
public:
  explicit CacheModel(const CacheConfig &config);

  /// @brief Simulates one load or store
  /// @return The level that served it (0 = L1), or SERVED_BY_MEMORY. An
  /// access that spans two lines reports the slower of the two.
  uint8_t Access(uint64_t address, uint32_t size);

private:
  struct Level {
    uint32_t sets = 1;
    uint32_t ways = 1;
    std::vector<uint64_t> tags;   // line address + 1; 0 marks an empty way
    std::vector<uint64_t> stamps; // last use, for LRU replacement
  };

  /// @brief Looks a line up, refreshing it on a hit
  bool Lookup(Level &level, uint64_t line);

  /// @brief Inserts a line, evicting the least recently used way
  void Fill(Level &level, uint64_t line);

  uint8_t AccessLine(uint64_t line);

  std::array<Level, CACHE_LEVELS> levels_;
  uint64_t clock_ = 0;
};

#endif // CACHE_MODEL_H
