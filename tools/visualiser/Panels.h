#ifndef VISUALISER_PANELS_H
#define VISUALISER_PANELS_H

// system includes
#include <array>
#include <cstddef>
#include <string>

// local includes
#include "CacheModel.h"
#include "Session.h"

struct ImFont;

/// @brief UI state that lives between frames
struct UiState {
  ImFont *mono = nullptr;     // for addresses, bitmasks and hex
  ImFont *large = nullptr;    // for board letters
  float scale = 1.0F;         // monitor content scale

  bool playing = false;
  float steps_per_second = 30.0F;
  double play_accumulator = 0.0;

  int seed = 1;
  int board_number = 0;
  std::array<char, 32> custom_board{};
  std::string status;

  CacheConfig cache_edit;
  bool cache_edit_loaded = false;

  bool follow_queues = true;
  size_t scrolled_step = static_cast<size_t>(-1);
  int scroll_frames = 0;
  bool show_untouched_lines = true;
  bool layout_checked = false;
};

/// @brief Draws every panel and handles playback and shortcuts
void DrawUi(Session &session, UiState &ui);

#endif // VISUALISER_PANELS_H
