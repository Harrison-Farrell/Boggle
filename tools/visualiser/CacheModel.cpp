#include "CacheModel.h"

// system includes
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

CacheConfig DetectHostCaches(CacheConfig config) {
#if defined(_WIN32)
  DWORD bytes = 0;
  GetLogicalProcessorInformation(nullptr, &bytes);
  std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> infos(
      bytes / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
  if (infos.empty() || !GetLogicalProcessorInformation(infos.data(), &bytes)) {
    return config;
  }
  // Hybrid CPUs list different caches for performance and efficiency cores.
  // Keep the first one of each level, which belongs to core 0.
  std::array<bool, CACHE_LEVELS> seen{};
  for (const auto &info : infos) {
    if (info.Relationship != RelationCache) {
      continue;
    }
    const CACHE_DESCRIPTOR &cache = info.Cache;
    if (cache.Level < 1 || cache.Level > CACHE_LEVELS ||
        cache.Type == CacheInstruction || seen[cache.Level - 1]) {
      continue;
    }
    seen[cache.Level - 1] = true;
    CacheLevelConfig &level = config.levels[cache.Level - 1];
    level.size_kb = static_cast<uint32_t>(cache.Size / 1024);
    // 0xFF means fully associative; model it as one set
    level.ways = cache.Associativity == 0xFF
                     ? level.size_kb * 1024 / CACHE_LINE_BYTES
                     : cache.Associativity;
    config.detected = true;
  }
#elif defined(_SC_LEVEL1_DCACHE_SIZE)
  const int names[CACHE_LEVELS][2] = {
      {_SC_LEVEL1_DCACHE_SIZE, _SC_LEVEL1_DCACHE_ASSOC},
      {_SC_LEVEL2_CACHE_SIZE, _SC_LEVEL2_CACHE_ASSOC},
      {_SC_LEVEL3_CACHE_SIZE, _SC_LEVEL3_CACHE_ASSOC},
  };
  for (uint32_t i = 0; i < CACHE_LEVELS; ++i) {
    const long size = sysconf(names[i][0]);
    const long ways = sysconf(names[i][1]);
    if (size > 0 && ways > 0) {
      config.levels[i].size_kb = static_cast<uint32_t>(size / 1024);
      config.levels[i].ways = static_cast<uint32_t>(ways);
      config.detected = true;
    }
  }
#endif
  return config;
}

CacheModel::CacheModel(const CacheConfig &config) {
  for (uint32_t i = 0; i < CACHE_LEVELS; ++i) {
    const CacheLevelConfig &source = config.levels[i];
    Level &level = levels_[i];
    const uint32_t lines =
        std::max(1U, source.size_kb * 1024 / CACHE_LINE_BYTES);
    level.ways = std::clamp(source.ways, 1U, lines);
    level.sets = std::max(1U, lines / level.ways);
    level.tags.assign(static_cast<size_t>(level.sets) * level.ways, 0);
    level.stamps.assign(level.tags.size(), 0);
  }
}

bool CacheModel::Lookup(Level &level, uint64_t line) {
  const size_t first = (line % level.sets) * level.ways;
  for (size_t way = first; way < first + level.ways; ++way) {
    if (level.tags[way] == line + 1) {
      level.stamps[way] = ++clock_;
      return true;
    }
  }
  return false;
}

void CacheModel::Fill(Level &level, uint64_t line) {
  const size_t first = (line % level.sets) * level.ways;
  size_t victim = first;
  for (size_t way = first; way < first + level.ways; ++way) {
    if (level.stamps[way] < level.stamps[victim]) {
      victim = way;
    }
  }
  level.tags[victim] = line + 1;
  level.stamps[victim] = ++clock_;
}

uint8_t CacheModel::AccessLine(uint64_t line) {
  uint8_t served = SERVED_BY_MEMORY;
  for (uint8_t i = 0; i < CACHE_LEVELS; ++i) {
    if (Lookup(levels_[i], line)) {
      served = i;
      break;
    }
  }
  for (uint8_t i = 0; i < served; ++i) {
    Fill(levels_[i], line);
  }
  return served;
}

uint8_t CacheModel::Access(uint64_t address, uint32_t size) {
  const uint64_t first = address / CACHE_LINE_BYTES;
  const uint64_t last = (address + std::max(size, 1U) - 1) / CACHE_LINE_BYTES;
  uint8_t served = 0;
  for (uint64_t line = first; line <= last; ++line) {
    served = std::max(served, AccessLine(line));
  }
  return served;
}
