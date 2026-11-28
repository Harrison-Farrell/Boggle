#include "Panels.h"

// system includes
#include <algorithm>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// external includes
#include <imgui.h>
#include <imgui_internal.h>

// local includes
#include "BoggleBoard/BoggleBoard.h"
#include "BoggleSolver/SolveTrace.h"
#include "CacheModel.h"
#include "Dictionary/CompactTrie.h"
#include "Dictionary/Dictionary.h"
#include "Session.h"

namespace {
using Step = SolveTrace::Step;
using StepKind = SolveTrace::StepKind;
using Region = SolveTrace::Region;
using RegionKind = SolveTrace::RegionKind;
using Access = SolveTrace::Access;

constexpr const char *WINDOW_CONTROLS = "Controls";
constexpr const char *WINDOW_CACHE = "Cache model";
constexpr const char *WINDOW_BOARD = "Board";
constexpr const char *WINDOW_STEP = "Step";
constexpr const char *WINDOW_QUEUES = "Queues";
constexpr const char *WINDOW_MEMORY = "Memory";
constexpr const char *WINDOW_TIMELINE = "Timeline";

constexpr std::array<const char *, 4> DICTIONARIES = {
    "basic_english_words_850.txt",
    "basic_english_words_2000.txt",
    "doublet_words_5557.txt",
    "boggle_words_138735.txt",
};

// ---- Colours ---------------------------------------------------------------

constexpr ImU32 COLOUR_CELL = IM_COL32(52, 56, 66, 255);
constexpr ImU32 COLOUR_CELL_BORDER = IM_COL32(90, 96, 110, 255);
constexpr ImU32 COLOUR_PATH = IM_COL32(56, 108, 196, 255);
constexpr ImU32 COLOUR_PATH_END = IM_COL32(92, 150, 240, 255);
constexpr ImU32 COLOUR_KEEP = IM_COL32(86, 204, 120, 255);
constexpr ImU32 COLOUR_MATCH = IM_COL32(236, 178, 64, 255);
constexpr ImU32 COLOUR_NEIGHBOUR = IM_COL32(150, 156, 170, 255);
constexpr ImU32 COLOUR_DROPPED = IM_COL32(222, 84, 84, 255);
constexpr ImU32 COLOUR_PENDING = IM_COL32(170, 120, 230, 255);
constexpr ImU32 COLOUR_TEXT = IM_COL32(235, 238, 245, 255);
constexpr ImU32 COLOUR_FAINT = IM_COL32(150, 154, 166, 255);
constexpr ImU32 COLOUR_UNTOUCHED = IM_COL32(48, 50, 58, 255);
constexpr ImU32 COLOUR_CURRENT = IM_COL32(255, 255, 255, 255);
constexpr ImU32 COLOUR_ARROW = IM_COL32(255, 255, 255, 190);

constexpr std::array<ImU32, CACHE_LEVELS + 1> COLOUR_SERVED = {
    IM_COL32(86, 204, 120, 255), // L1
    IM_COL32(226, 204, 72, 255), // L2
    IM_COL32(240, 144, 60, 255), // L3
    IM_COL32(222, 72, 72, 255),  // memory
};
constexpr std::array<const char *, CACHE_LEVELS + 1> SERVED_NAMES = {
    "L1", "L2", "L3", "DRAM"};

// Row tints in the queue tables
constexpr ImU32 ROW_READ = IM_COL32(56, 108, 196, 120);
constexpr ImU32 ROW_WRITE = IM_COL32(86, 204, 120, 100);
constexpr ImU32 ROW_SPECULATIVE = IM_COL32(222, 84, 84, 90);
constexpr ImU32 ROW_DONE = IM_COL32(90, 90, 110, 70);

// Phase colours on the timeline
ImU32 StageColour(StepKind kind) {
  switch (kind) {
  case StepKind::PrepareLetters:
    return IM_COL32(120, 124, 136, 255);
  case StepKind::SeedEdge:
    return COLOUR_PENDING;
  case StepKind::BeginLevel:
  case StepKind::FilterPath:
    return COLOUR_PATH;
  case StepKind::BeginExpandPass:
  case StepKind::ExpandEntry:
    return IM_COL32(60, 160, 110, 255);
  default:
    return COLOUR_MATCH;
  }
}

ImVec4 Vec4(ImU32 colour) { return ImGui::ColorConvertU32ToFloat4(colour); }

// ---- Text helpers ----------------------------------------------------------

/// @brief Switches to the monospace font for the rest of the scope
class MonoFont {
public:
  explicit MonoFont(const UiState &ui) : pushed_(ui.mono != nullptr) {
    if (pushed_) {
      ImGui::PushFont(ui.mono);
    }
  }
  ~MonoFont() {
    if (pushed_) {
      ImGui::PopFont();
    }
  }
  MonoFont(const MonoFont &) = delete;
  MonoFont &operator=(const MonoFont &) = delete;

private:
  bool pushed_;
};

const char *KindName(StepKind kind) {
  switch (kind) {
  case StepKind::PrepareLetters:
    return "PrepareLetters";
  case StepKind::SeedEdge:
    return "SeedEdge";
  case StepKind::BeginLevel:
    return "BeginLevel";
  case StepKind::FilterPath:
    return "FilterPath";
  case StepKind::BeginExpandPass:
    return "BeginExpandPass";
  case StepKind::ExpandEntry:
    return "ExpandEntry";
  case StepKind::DedupCandidate:
    return "DedupCandidate";
  case StepKind::EmitWord:
    return "EmitWord";
  case StepKind::ClearFoundBits:
    return "ClearFoundBits";
  }
  return "?";
}

const char *Description(StepKind kind) {
  switch (kind) {
  case StepKind::PrepareLetters:
    return "Before searching, the 16 board letters become indices 0-25 with "
           "one 16-byte SIMD load, and each cell gets a lower_letters mask "
           "(every letter alphabetically before its own). Later, "
           "popcount(node.mask & lower_letters[cell]) finds a child's index "
           "without a 26-entry table per node.";
  case StepKind::SeedEdge:
    return "Seeding skips the first two levels. For each of the 84 board "
           "edges, one load from the 1,728-byte pair table gives the trie "
           "node of the 2-letter prefix. The 8-byte path is always stored; "
           "the write pointer only advances when the node is non-zero, so a "
           "dead prefix costs a store but never a branch.";
  case StepKind::BeginLevel:
    return "Buffers are checked for capacity. level_ holds this level's "
           "paths and next_level_ receives the paths one cell longer; the "
           "two vectors swap after every level, so no memory is allocated.";
  case StepKind::FilterPath:
    return "Phase A loads one 8-byte path and its 8-byte trie node. The word "
           "hit is recorded without a branch. matching_cells() projects the "
           "node's child letters onto the 16 cells in a few SSSE3 "
           "instructions; ANDed with the last cell's neighbours and the "
           "unvisited cells it gives keep. A path with keep == 0 is a dead "
           "end: the next path overwrites its active_ slot.";
  case StepKind::BeginExpandPass:
    return "Phase B walks active_ in passes. Each pass emits up to two "
           "children per entry and compacts the entries that still have "
           "cells left, so each pass is a straight loop whose iteration "
           "count does not depend on the data.";
  case StepKind::ExpandEntry:
    return "One active entry emits the children for its two lowest keep "
           "cells. A child's trie index is first_child + popcount(mask & "
           "lower_letters[cell]), and its 64-bit path is built with "
           "CELL_PACKED[cell]. The second store is speculative when only one "
           "cell was left. If cells remain, the entry is rewritten in place "
           "for the next pass.";
  case StepKind::DedupCandidate:
    return "After the search, each recorded word hit tests and sets one bit "
           "in found_word_bits_ (one bit per trie node). The node is written "
           "back unconditionally; the unique count only advances for a new "
           "word.";
  case StepKind::EmitWord:
    return "Each unique word becomes a string_view into the trie's word "
           "text: two 4-byte loads and one 16-byte store. No letters are "
           "copied.";
  case StepKind::ClearFoundBits:
    return "Only the 64-bit blocks this board touched are zeroed, so the "
           "next solve starts clean without clearing the whole bitset.";
  }
  return "";
}

std::vector<const char *> Operations(StepKind kind) {
  switch (kind) {
  case StepKind::PrepareLetters:
    return {"1 load (16 B): the board",
            "SIMD: pand, psubb, paddusb, psrlw, pshufb, pminub (letter "
            "indices, byte and bit selectors)",
            "1 store (16 B): clamped_letters",
            "16 x (shift, subtract, 4-byte store): lower_letters, plus "
            "entry 32"};
  case StepKind::SeedEdge:
    return {"tzcnt + blsr: next neighbour of c0",
            "3 loads: clamped_letters[c1], pair-table entry, CELL_PACKED[c1]",
            "2 x or: assemble the 64-bit path",
            "1 store (8 B) + compare + add: branchless advance",
            "once per start cell: row select, NEIGHBOUR_MASKS[c0]"};
  case StepKind::FilterPath:
    return {"2 loads (8 B each): the path, its trie node",
            "1 store (4 B) + shift + add: branchless word hit",
            "matching_cells: movd + pshufd (broadcast), pshufb, pand, paddb, "
            "pmovmskb",
            "2 x andn: drop visited cells, keep neighbours",
            "1 store (16 B) + compare + add: branchless active entry"};
  case StepKind::ExpandEntry:
    return {"1 load (16 B): the active entry",
            "2 x tzcnt, 2 x blsr: the two lowest keep cells",
            "2 x (and, popcnt, add): child trie indices",
            "4 loads: lower_letters[c0], lower_letters[c1], CELL_PACKED[c0], "
            "CELL_PACKED[c1]",
            "2 stores (8 B): child paths; 1 store (16 B): compacted entry",
            "2 x (compare + add): branchless advances"};
  case StepKind::DedupCandidate:
    return {"2 loads: candidate node (4 B), found-bits block (8 B)",
            "shift, test, or: is this node new?",
            "2 stores: bits block (8 B), node (4 B); 1 add (branchless)"};
  case StepKind::EmitWord:
    return {"2 loads (4 B each): node, word span",
            "shift + mask: offset and length",
            "1 store (16 B): the string_view"};
  case StepKind::ClearFoundBits:
    return {"1 load (4 B): node", "1 store (8 B): zero its bits block"};
  default:
    return {"Bookkeeping only: no loads or stores are recorded"};
  }
}

std::string CellGrid(uint16_t mask) {
  std::string text;
  for (uint32_t cell = 0; cell < BOARD_SIZE; ++cell) {
    if (cell != 0 && cell % BOARD_WIDTH == 0) {
      text += ' ';
    }
    text += ((mask >> cell) & 1U) != 0 ? '#' : '.';
  }
  return text;
}

std::string MaskLetters(uint32_t mask) {
  std::string text;
  for (uint32_t letter = 0; letter < Dictionary::ALPHABET_SIZE; ++letter) {
    if (((mask >> letter) & 1U) != 0) {
      text += static_cast<char>('A' + letter);
    }
  }
  if (text.empty()) {
    text = "-";
  }
  if ((mask & CompactTrie::END_OF_WORD_BIT) != 0) {
    text += "  +word";
  }
  return text;
}

std::string Face(char letter) {
  return letter == 'Q' || letter == 'q' ? "Qu" : std::string(1, letter);
}

std::string CellName(const Session &session, uint32_t cell) {
  if (cell >= BOARD_SIZE) {
    return "-";
  }
  char text[32];
  std::snprintf(text, sizeof(text), "%s (cell %u)",
                Face(session.Board()[cell]).c_str(), cell);
  return text;
}

std::string Hex(const Access &access) {
  if (!access.write) {
    return "";
  }
  char text[48];
  if (access.size > 8) {
    std::snprintf(text, sizeof(text), "%016llx %016llx",
                  static_cast<unsigned long long>(access.value[1]),
                  static_cast<unsigned long long>(access.value[0]));
  } else {
    const uint64_t mask = access.size >= 8
                              ? ~0ULL
                              : (1ULL << (access.size * 8U)) - 1ULL;
    std::snprintf(text, sizeof(text), "%0*llx", access.size * 2,
                  static_cast<unsigned long long>(access.value[0] & mask));
  }
  return text;
}

std::string WordAt(const Session &session, uint32_t node) {
  const CompactTrie *trie = session.Trie();
  if (trie == nullptr || node >= trie->GetTotalNodes() ||
      !trie->IsWord(static_cast<int32_t>(node))) {
    return session.Prefix(node);
  }
  return std::string(trie->GetWord(static_cast<int32_t>(node)));
}

template <typename T>
T ReadShadow(const Session &session, uint16_t region, size_t offset) {
  T value{};
  if (region == SolveTrace::NO_REGION) {
    return value;
  }
  const std::vector<uint8_t> &shadow = session.Shadow(region);
  if (offset + sizeof(T) <= shadow.size()) {
    std::memcpy(&value, shadow.data() + offset, sizeof(T));
  }
  return value;
}

void HelpMarker(const char *text) {
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  if (ImGui::BeginItemTooltip()) {
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0F);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

/// @brief Draws a cell mask as a tiny 4x4 board, one text line tall
void MiniGrid(uint16_t mask, ImU32 colour, const char *tooltip) {
  const float cell =
      std::max(3.0F, std::floor(ImGui::GetTextLineHeight() / BOARD_HEIGHT));
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  for (uint32_t c = 0; c < BOARD_SIZE; ++c) {
    const ImVec2 a(origin.x + static_cast<float>(c % BOARD_WIDTH) * cell,
                   origin.y + static_cast<float>(c / BOARD_WIDTH) * cell);
    draw->AddRectFilled(a, ImVec2(a.x + cell - 1.0F, a.y + cell - 1.0F),
                        ((mask >> c) & 1U) != 0 ? colour : COLOUR_UNTOUCHED);
  }
  ImGui::Dummy(ImVec2(cell * BOARD_WIDTH, cell * BOARD_HEIGHT));
  if (tooltip != nullptr) {
    ImGui::SetItemTooltip("%s", tooltip);
  }
}

void Swatch(ImU32 colour, const char *label, bool outline) {
  const float size = ImGui::GetTextLineHeight();
  const ImVec2 pos = ImGui::GetCursorScreenPos();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  if (outline) {
    draw->AddRect(pos, ImVec2(pos.x + size, pos.y + size), colour, 2.0F, 0,
                  2.5F);
  } else {
    draw->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size), colour,
                        2.0F);
  }
  ImGui::Dummy(ImVec2(size, size));
  ImGui::SameLine();
  ImGui::TextUnformatted(label);
}

// ---- Navigation ------------------------------------------------------------

void SeekPhase(Session &session, int direction) {
  const size_t current = session.CurrentStep();
  const size_t phase = session.PhaseOf(current);
  const auto &phases = session.Phases();
  if (direction > 0) {
    if (phase + 1 < phases.size()) {
      session.Seek(phases[phase + 1].first_step);
    } else {
      session.Seek(session.Steps().size() - 1);
    }
  } else if (current > phases[phase].first_step) {
    session.Seek(phases[phase].first_step);
  } else if (phase > 0) {
    session.Seek(phases[phase - 1].first_step);
  }
}

void SeekNextWordHit(Session &session) {
  const auto &steps = session.Steps();
  for (size_t i = session.CurrentStep() + 1; i < steps.size(); ++i) {
    if (steps[i].kind == StepKind::FilterPath && steps[i].is_word) {
      session.Seek(i);
      return;
    }
  }
}

void SeekWord(Session &session, std::string_view word) {
  const CompactTrie *trie = session.Trie();
  const auto &steps = session.Steps();
  for (size_t i = 0; i < steps.size(); ++i) {
    const Step &step = steps[i];
    if (step.kind == StepKind::FilterPath && step.is_word &&
        trie->GetWord(static_cast<int32_t>(step.node)).data() ==
            word.data()) {
      session.Seek(i);
      return;
    }
  }
}

void HandleShortcuts(Session &session, UiState &ui) {
  const ImGuiIO &io = ImGui::GetIO();
  if (io.WantTextInput || !session.HasTrace()) {
    return;
  }
  const size_t current = session.CurrentStep();
  const size_t last = session.Steps().size() - 1;
  if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
    session.Seek(std::min(current + 1, last));
  }
  if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) && current > 0) {
    session.Seek(current - 1);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_PageDown) ||
      ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
    SeekPhase(session, 1);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_PageUp) ||
      ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
    SeekPhase(session, -1);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Home)) {
    session.Seek(0);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_End)) {
    session.Seek(last);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_W)) {
    SeekNextWordHit(session);
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
    ui.playing = !ui.playing;
  }
}

void AdvancePlayback(Session &session, UiState &ui) {
  if (!ui.playing || !session.HasTrace()) {
    return;
  }
  const size_t last = session.Steps().size() - 1;
  ui.play_accumulator += ImGui::GetIO().DeltaTime * ui.steps_per_second;
  const auto advance = static_cast<size_t>(ui.play_accumulator);
  if (advance == 0) {
    return;
  }
  ui.play_accumulator -= static_cast<double>(advance);
  const size_t target = std::min(session.CurrentStep() + advance, last);
  session.Seek(target);
  if (target == last) {
    ui.playing = false;
  }
}

// ---- Controls --------------------------------------------------------------

void DrawControls(Session &session, UiState &ui) {
  if (!ImGui::Begin(WINDOW_CONTROLS)) {
    ImGui::End();
    return;
  }

  ImGui::SeparatorText("Dictionary");
  ImGui::SetNextItemWidth(-FLT_MIN);
  const std::string loaded =
      std::filesystem::path(session.DictionaryPath()).filename().string();
  if (ImGui::BeginCombo("##dictionary", loaded.c_str())) {
    for (const char *name : DICTIONARIES) {
      if (ImGui::Selectable(name, loaded == name)) {
        const std::string path = std::string(BOGGLE_RESOURCES_DIR) + "/" + name;
        ui.status =
            session.LoadDictionary(path) ? "" : "Could not read " + path;
      }
    }
    ImGui::EndCombo();
  }
  if (const CompactTrie *trie = session.Trie()) {
    ImGui::Text("%zu words, %zu trie nodes", trie->GetTotalWords(),
                trie->GetTotalNodes());
    ImGui::Text("Node array: %.1f KB (%zu cache lines)",
                static_cast<double>(trie->GetTotalNodes() * 8) / 1024.0,
                (trie->GetTotalNodes() * 8 + CACHE_LINE_BYTES - 1) /
                    CACHE_LINE_BYTES);
  }
  if (!ui.status.empty()) {
    ImGui::TextColored(Vec4(COLOUR_DROPPED), "%s", ui.status.c_str());
  }

  ImGui::SeparatorText("Board");
  bool board_changed = false;
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0F);
  board_changed |= ImGui::InputInt("Seed", &ui.seed);
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0F);
  board_changed |= ImGui::InputInt("Board #", &ui.board_number);
  ui.board_number = std::max(ui.board_number, 0);
  if (ImGui::Button("Random board")) {
    ui.seed = static_cast<int>(std::random_device{}() & 0x7FFFFFFF);
    ui.board_number = 0;
    board_changed = true;
  }
  if (board_changed) {
    session.SetSeededBoard(static_cast<uint32_t>(ui.seed),
                           static_cast<uint32_t>(ui.board_number));
  }

  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0F);
  ImGui::InputTextWithHint("##letters", "16 letters", ui.custom_board.data(),
                           ui.custom_board.size(),
                           ImGuiInputTextFlags_CharsUppercase);
  ImGui::SameLine();
  if (ImGui::Button("Solve letters")) {
    std::array<char, BOARD_SIZE> letters{};
    size_t count = 0;
    for (const char c : std::string_view(ui.custom_board.data())) {
      if (c >= 'A' && c <= 'Z' && count < BOARD_SIZE) {
        letters[count++] = c;
      }
    }
    if (count == BOARD_SIZE) {
      session.SetBoard(letters);
      ui.status.clear();
    } else {
      ui.status = "Enter exactly 16 letters (row by row; Q means Qu)";
    }
  }

  if (!session.HasTrace()) {
    ImGui::End();
    return;
  }

  ImGui::SeparatorText("Step");
  const size_t last = session.Steps().size() - 1;
  const float button = ImGui::GetFrameHeight() * 1.6F;
  if (ImGui::Button("|<", ImVec2(button, 0))) {
    session.Seek(0);
  }
  ImGui::SetItemTooltip("First step (Home)");
  ImGui::SameLine();
  if (ImGui::Button("<<", ImVec2(button, 0))) {
    SeekPhase(session, -1);
  }
  ImGui::SetItemTooltip("Previous phase (Page Up)");
  ImGui::SameLine();
  if (ImGui::Button("<", ImVec2(button, 0)) && session.CurrentStep() > 0) {
    session.Seek(session.CurrentStep() - 1);
  }
  ImGui::SetItemTooltip("Previous step (Left)");
  ImGui::SameLine();
  if (ImGui::Button(ui.playing ? "||" : "|>", ImVec2(button, 0))) {
    ui.playing = !ui.playing;
    if (ui.playing && session.CurrentStep() == last) {
      session.Seek(0);
    }
  }
  ImGui::SetItemTooltip("Play / pause (Space)");
  ImGui::SameLine();
  if (ImGui::Button(">", ImVec2(button, 0))) {
    session.Seek(std::min(session.CurrentStep() + 1, last));
  }
  ImGui::SetItemTooltip("Next step (Right)");
  ImGui::SameLine();
  if (ImGui::Button(">>", ImVec2(button, 0))) {
    SeekPhase(session, 1);
  }
  ImGui::SetItemTooltip("Next phase (Page Down)");
  ImGui::SameLine();
  if (ImGui::Button(">|", ImVec2(button, 0))) {
    session.Seek(last);
  }
  ImGui::SetItemTooltip("Last step (End)");

  if (ImGui::Button("Next word hit")) {
    SeekNextWordHit(session);
  }
  ImGui::SetItemTooltip("Next Phase A path that ends a word (W)");

  int step = static_cast<int>(session.CurrentStep());
  ImGui::SetNextItemWidth(-FLT_MIN);
  if (ImGui::SliderInt("##step", &step, 0, static_cast<int>(last),
                       "step %d")) {
    session.Seek(static_cast<size_t>(step));
  }
  ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0F);
  ImGui::SliderFloat("Steps / s", &ui.steps_per_second, 1.0F, 5000.0F,
                     "%.0f", ImGuiSliderFlags_Logarithmic);
  ImGui::TextDisabled("Keys: Left/Right step, Up/Down phase, W word, Space");

  ImGui::SeparatorText("Result");
  ImGui::Text("%zu words found in %zu steps, %zu accesses",
              session.Words().size(), session.Steps().size(),
              session.Trace().Accesses().size());
  if (session.WordsMatchUntraced()) {
    ImGui::TextColored(Vec4(COLOUR_KEEP), "Traced words match SolveInto");
  } else {
    ImGui::TextColored(Vec4(COLOUR_DROPPED),
                       "Traced words DIFFER from SolveInto");
  }
  if (!session.Trace().UsedSimdFilter()) {
    ImGui::TextColored(Vec4(COLOUR_MATCH),
                       "Built without SSSE3: the scalar filter's table "
                       "reads are not traced. Use a Release build.");
  }

  // Words are faint until deduplication confirms them
  const size_t confirmed = session.Current().unique_size;
  ImGui::TextDisabled("Click a word to jump to the path that first finds it");
  if (ImGui::BeginChild("words", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
    const auto &words = session.Words();
    for (size_t i = 0; i < words.size(); ++i) {
      const std::string word(words[i]);
      const bool emitted = i < confirmed;
      if (!emitted) {
        ImGui::PushStyleColor(ImGuiCol_Text, Vec4(COLOUR_FAINT));
      }
      if (ImGui::Selectable(word.c_str())) {
        SeekWord(session, words[i]);
      }
      if (!emitted) {
        ImGui::PopStyleColor();
      }
    }
  }
  ImGui::EndChild();
  ImGui::End();
}

// ---- Cache model -----------------------------------------------------------

void DrawCache(Session &session, UiState &ui) {
  if (!ui.cache_edit_loaded) {
    ui.cache_edit = session.Cache();
    ui.cache_edit_loaded = true;
  }
  if (!ImGui::Begin(WINDOW_CACHE)) {
    ImGui::End();
    return;
  }
  ImGui::TextWrapped(
      "Each recorded access runs through a set-associative LRU model. It "
      "has no prefetcher and charges every miss in full, so it shows where "
      "data lives rather than exact timings.");
  ImGui::TextDisabled(session.Cache().detected
                          ? "Sizes and ways detected from this machine"
                          : "Using default sizes");

  const float width = ImGui::GetFontSize() * 6.0F;
  for (uint32_t i = 0; i < CACHE_LEVELS; ++i) {
    CacheLevelConfig &level = ui.cache_edit.levels[i];
    ImGui::PushID(static_cast<int>(i));
    ImGui::SeparatorText(SERVED_NAMES[i]);
    ImGui::SetNextItemWidth(width);
    ImGui::InputScalar("KB", ImGuiDataType_U32, &level.size_kb);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(width);
    ImGui::InputScalar("ways", ImGuiDataType_U32, &level.ways);
    ImGui::SetNextItemWidth(width);
    ImGui::InputScalar("cycles", ImGuiDataType_U32, &level.latency_cycles);
    const uint32_t lines = level.size_kb * 1024 / CACHE_LINE_BYTES;
    ImGui::SameLine();
    ImGui::TextDisabled("%u lines, %u sets", lines,
                        level.ways > 0 ? lines / level.ways : 0);
    ImGui::PopID();
  }
  ImGui::SeparatorText("Memory");
  ImGui::SetNextItemWidth(width);
  ImGui::InputScalar("DRAM cycles", ImGuiDataType_U32,
                     &ui.cache_edit.memory_latency_cycles);
  const uint32_t min_boards = 0;
  const uint32_t max_boards = 64;
  ImGui::SetNextItemWidth(width * 2.0F);
  ImGui::SliderScalar("Warm-up boards", ImGuiDataType_U32,
                      &ui.cache_edit.warmup_boards, &min_boards, &max_boards);
  HelpMarker("Other random boards solved before this one, so the caches "
             "hold what a long run of solves leaves behind. Use 0 to see a "
             "cold start.");

  if (ImGui::Button("Apply")) {
    session.SetCacheConfig(ui.cache_edit);
  }
  ImGui::SameLine();
  if (ImGui::Button("This machine")) {
    ui.cache_edit = DetectHostCaches(ui.cache_edit);
  }

  if (const CompactTrie *trie = session.Trie()) {
    const double node_kb =
        static_cast<double>(trie->GetTotalNodes() * 8) / 1024.0;
    const char *fits = "none of the caches";
    for (uint32_t i = 0; i < CACHE_LEVELS; ++i) {
      if (node_kb <= session.Cache().levels[i].size_kb) {
        fits = SERVED_NAMES[i];
        break;
      }
    }
    ImGui::Spacing();
    ImGui::TextWrapped("The trie node array (%.1f KB) fits in %s.", node_kb,
                       fits);
  }
  ImGui::End();
}

// ---- Board -----------------------------------------------------------------

struct BoardOverlay {
  std::vector<uint8_t> path;
  uint16_t neighbours = 0;
  uint16_t matching = 0;
  uint16_t keep = 0;
  uint16_t pending = 0;
  int alternate = -1;
  bool dropped = false;
  std::string caption;
};

BoardOverlay ComputeOverlay(const Session &session) {
  const Step &step = session.Current();
  const auto &board = session.Board();
  BoardOverlay overlay;
  char text[256];

  switch (step.kind) {
  case StepKind::SeedEdge: {
    overlay.path = {step.cell0, step.cell1};
    overlay.dropped = !step.kept;
    const std::string pair = Face(board[step.cell0]) + Face(board[step.cell1]);
    if (step.kept) {
      std::snprintf(text, sizeof(text),
                    "Seed edge %u -> %u: pair table gives node %u for \"%s\"",
                    step.cell0, step.cell1, step.node, pair.c_str());
    } else {
      std::snprintf(text, sizeof(text),
                    "Seed edge %u -> %u: no word starts with \"%s\"; the "
                    "store is overwritten by the next edge",
                    step.cell0, step.cell1, pair.c_str());
    }
    break;
  }
  case StepKind::FilterPath: {
    const int last = Session::CellFromNeighbours(step.neighbours);
    overlay.path = session.PathCells(step.node, step.visited, last);
    if (overlay.path.empty() && last >= 0) {
      overlay.path = {static_cast<uint8_t>(last)};
    }
    overlay.neighbours = step.neighbours;
    overlay.matching = step.matching;
    overlay.keep = step.keep;
    overlay.dropped = !step.kept;
    const std::string prefix = session.Prefix(step.node);
    std::snprintf(text, sizeof(text), "Path \"%s\" (node %u)%s: %s",
                  prefix.c_str(), step.node,
                  step.is_word ? " is a word" : "",
                  step.kept ? "extends into the green cells"
                            : "dead end, no unused neighbour continues a "
                              "word");
    break;
  }
  case StepKind::ExpandEntry: {
    overlay.path = session.PathCells(
        step.child0, static_cast<uint16_t>(step.visited | (1U << step.cell0)),
        step.cell0);
    overlay.alternate = step.cell1 == 0xFF ? -1 : step.cell1;
    uint16_t emitted = static_cast<uint16_t>(1U << step.cell0);
    if (overlay.alternate >= 0) {
      emitted |= static_cast<uint16_t>(1U << step.cell1);
    }
    overlay.pending = static_cast<uint16_t>(step.keep & ~emitted);
    std::string children = "\"" + session.Prefix(step.child0) + "\"";
    if (overlay.alternate >= 0) {
      children += " and \"" + session.Prefix(step.child1) + "\"";
    }
    std::snprintf(text, sizeof(text), "Emits %s; %s", children.c_str(),
                  overlay.pending != 0
                      ? "cells left for the next pass (purple)"
                      : "entry finished");
    break;
  }
  case StepKind::DedupCandidate:
  case StepKind::EmitWord:
  case StepKind::ClearFoundBits: {
    overlay.path = session.PathCells(step.node, 0xFFFF, -1);
    const std::string word = WordAt(session, step.node);
    const char *note = "";
    if (step.kind == StepKind::DedupCandidate) {
      note = step.kept ? ": new word" : ": duplicate, another path found it";
    }
    std::snprintf(text, sizeof(text), "\"%s\"%s", word.c_str(), note);
    overlay.dropped = step.kind == StepKind::DedupCandidate && !step.kept;
    break;
  }
  default:
    std::snprintf(text, sizeof(text), "%s",
                  session.Phases()[session.PhaseOf(session.CurrentStep())]
                      .label.c_str());
    break;
  }
  overlay.caption = text;
  return overlay;
}

void DrawArrow(ImDrawList *draw, ImVec2 from, ImVec2 to, float inset,
               float thickness) {
  const ImVec2 delta(to.x - from.x, to.y - from.y);
  const float length = std::sqrt(delta.x * delta.x + delta.y * delta.y);
  if (length < 1.0F) {
    return;
  }
  const ImVec2 dir(delta.x / length, delta.y / length);
  const ImVec2 start(from.x + dir.x * inset, from.y + dir.y * inset);
  const ImVec2 tip(to.x - dir.x * inset, to.y - dir.y * inset);
  const float head = thickness * 3.0F;
  const ImVec2 base(tip.x - dir.x * head, tip.y - dir.y * head);
  const ImVec2 normal(-dir.y * head * 0.6F, dir.x * head * 0.6F);
  draw->AddLine(start, base, COLOUR_ARROW, thickness);
  draw->AddTriangleFilled(tip, ImVec2(base.x + normal.x, base.y + normal.y),
                          ImVec2(base.x - normal.x, base.y - normal.y),
                          COLOUR_ARROW);
}

void DrawBoard(Session &session, UiState &ui) {
  if (!ImGui::Begin(WINDOW_BOARD) || !session.HasTrace()) {
    ImGui::End();
    return;
  }
  const BoardOverlay overlay = ComputeOverlay(session);
  ImGui::TextWrapped("%s", overlay.caption.c_str());

  const float legend = ImGui::GetFrameHeightWithSpacing() * 2.2F;
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  const float side = std::max(160.0F, std::min(avail.x, avail.y - legend));
  const float cell = side / BOARD_WIDTH;
  const float pad = cell * 0.05F;
  const float rounding = cell * 0.12F;
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImDrawList *draw = ImGui::GetWindowDrawList();

  std::array<int, BOARD_SIZE> order{};
  order.fill(-1);
  for (size_t i = 0; i < overlay.path.size(); ++i) {
    order[overlay.path[i]] = static_cast<int>(i);
  }
  const int last = overlay.path.empty() ? -1 : overlay.path.back();

  auto centre = [&](uint32_t c) {
    return ImVec2(origin.x + (static_cast<float>(c % BOARD_WIDTH) + 0.5F) *
                                 cell,
                  origin.y + (static_cast<float>(c / BOARD_WIDTH) + 0.5F) *
                                 cell);
  };

  ImFont *font = ui.large != nullptr ? ui.large : ImGui::GetFont();
  for (uint32_t c = 0; c < BOARD_SIZE; ++c) {
    const auto x = static_cast<float>(c % BOARD_WIDTH);
    const auto y = static_cast<float>(c / BOARD_WIDTH);
    const ImVec2 a(origin.x + x * cell + pad, origin.y + y * cell + pad);
    const ImVec2 b(origin.x + (x + 1) * cell - pad,
                   origin.y + (y + 1) * cell - pad);
    const uint16_t bit = static_cast<uint16_t>(1U << c);

    ImU32 fill = COLOUR_CELL;
    if (order[c] >= 0) {
      fill = static_cast<int>(c) == last
                 ? (overlay.dropped ? COLOUR_DROPPED : COLOUR_PATH_END)
                 : COLOUR_PATH;
    }
    draw->AddRectFilled(a, b, fill, rounding);

    const float thick = std::max(3.0F, cell * 0.06F);
    if ((overlay.keep & bit) != 0) {
      draw->AddRect(a, b, COLOUR_KEEP, rounding, 0, thick);
    } else if ((overlay.pending & bit) != 0) {
      draw->AddRect(a, b, COLOUR_PENDING, rounding, 0, thick);
    } else if (overlay.alternate == static_cast<int>(c)) {
      draw->AddRect(a, b, COLOUR_PATH_END, rounding, 0, thick);
    } else if ((overlay.neighbours & bit) != 0) {
      draw->AddRect(a, b, COLOUR_NEIGHBOUR, rounding, 0, 1.5F);
    } else {
      draw->AddRect(a, b, COLOUR_CELL_BORDER, rounding, 0, 1.0F);
    }

    const std::string face = Face(session.Board()[c]);
    const float size = cell * 0.42F;
    const ImVec2 text_size =
        font->CalcTextSizeA(size, FLT_MAX, 0.0F, face.c_str());
    const ImVec2 mid = centre(c);
    draw->AddText(font, size,
                  ImVec2(mid.x - text_size.x * 0.5F,
                         mid.y - text_size.y * 0.5F),
                  (overlay.matching & bit) != 0 ? COLOUR_MATCH : COLOUR_TEXT,
                  face.c_str());

    char label[8];
    std::snprintf(label, sizeof(label), "%u", c);
    draw->AddText(ImVec2(a.x + pad, a.y + pad * 0.5F), COLOUR_FAINT, label);
  }
  for (size_t i = 0; i + 1 < overlay.path.size(); ++i) {
    DrawArrow(draw, centre(overlay.path[i]), centre(overlay.path[i + 1]),
              cell * 0.28F, std::max(2.0F, cell * 0.035F));
  }
  // Path order on top of the arrows
  for (uint32_t c = 0; c < BOARD_SIZE; ++c) {
    if (order[c] < 0) {
      continue;
    }
    char label[8];
    std::snprintf(label, sizeof(label), "#%d", order[c] + 1);
    const ImVec2 label_size = ImGui::CalcTextSize(label);
    const ImVec2 corner(
        origin.x + static_cast<float>(c % BOARD_WIDTH + 1) * cell - pad * 2,
        origin.y + static_cast<float>(c / BOARD_WIDTH + 1) * cell - pad * 2);
    draw->AddRectFilled(ImVec2(corner.x - label_size.x - 4.0F,
                               corner.y - label_size.y),
                        corner, IM_COL32(20, 22, 28, 200), 3.0F);
    draw->AddText(ImVec2(corner.x - label_size.x - 2.0F,
                         corner.y - label_size.y),
                  COLOUR_TEXT, label);
  }
  ImGui::Dummy(ImVec2(side, side));

  Swatch(COLOUR_PATH, "path", false);
  ImGui::SameLine();
  Swatch(COLOUR_PATH_END, "last cell", false);
  ImGui::SameLine();
  Swatch(COLOUR_DROPPED, "dropped", false);
  ImGui::SameLine();
  Swatch(COLOUR_KEEP, "keep", true);
  Swatch(COLOUR_MATCH, "letter has a child", false);
  ImGui::SameLine();
  Swatch(COLOUR_NEIGHBOUR, "neighbour", true);
  ImGui::SameLine();
  Swatch(COLOUR_PENDING, "next pass", true);
  ImGui::End();
}

// ---- Step inspector --------------------------------------------------------

void FieldRow(const char *name, const std::string &value, const UiState &ui,
              bool mono = false) {
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::TextDisabled("%s", name);
  ImGui::TableNextColumn();
  if (mono) {
    const MonoFont font(ui);
    ImGui::TextUnformatted(value.c_str());
  } else {
    ImGui::TextUnformatted(value.c_str());
  }
}

std::string Number(uint64_t value) { return std::to_string(value); }

void DrawFields(const Session &session, const Step &step, const UiState &ui) {
  if (!ImGui::BeginTable("fields", 2,
                         ImGuiTableFlags_SizingFixedFit |
                             ImGuiTableFlags_RowBg)) {
    return;
  }
  const char *yes_no[2] = {"no", "yes"};
  switch (step.kind) {
  case StepKind::SeedEdge:
    FieldRow("edge", CellName(session, step.cell0) + " -> " +
                         CellName(session, step.cell1),
             ui);
    FieldRow("pair-table node", Number(step.node), ui);
    FieldRow("kept", yes_no[step.kept ? 1 : 0], ui);
    FieldRow("level_ slot", Number(step.write_index), ui);
    break;
  case StepKind::FilterPath:
    FieldRow("level_ index", Number(step.index), ui);
    FieldRow("trie node", Number(step.node), ui);
    FieldRow("prefix", "\"" + session.Prefix(step.node) + "\"", ui);
    FieldRow("ends a word", yes_no[step.is_word ? 1 : 0], ui);
    FieldRow("child letters", MaskLetters(step.mask), ui, true);
    FieldRow("first_child", Number(step.first_child), ui);
    FieldRow("visited", CellGrid(step.visited), ui, true);
    FieldRow("neighbours", CellGrid(step.neighbours), ui, true);
    FieldRow("matching", CellGrid(step.matching), ui, true);
    FieldRow("keep", CellGrid(step.keep), ui, true);
    FieldRow("active_ slot", Number(step.write_index) +
                                 (step.kept ? "" : " (reused by next path)"),
             ui);
    break;
  case StepKind::ExpandEntry:
    FieldRow("active_ index", Number(step.index), ui);
    FieldRow("written back to", Number(step.write_index) +
                                    (step.kept ? "" : " (slot reused)"),
             ui);
    FieldRow("keep", CellGrid(step.keep), ui, true);
    FieldRow("child 0", CellName(session, step.cell0) + " -> node " +
                            Number(step.child0) + " \"" +
                            session.Prefix(step.child0) + "\"",
             ui);
    if (step.cell1 != 0xFF) {
      FieldRow("child 1", CellName(session, step.cell1) + " -> node " +
                              Number(step.child1) + " \"" +
                              session.Prefix(step.child1) + "\"",
               ui);
    }
    FieldRow("next_level_ size", Number(step.next_size), ui);
    break;
  case StepKind::DedupCandidate:
    FieldRow("candidate index", Number(step.index), ui);
    FieldRow("word", WordAt(session, step.node), ui);
    FieldRow("bit", "block " + Number(step.node >> 6) + ", bit " +
                        Number(step.node & 63),
             ui);
    FieldRow("new", yes_no[step.kept ? 1 : 0], ui);
    break;
  case StepKind::EmitWord:
    FieldRow("index", Number(step.index), ui);
    FieldRow("word", WordAt(session, step.node), ui);
    break;
  case StepKind::ClearFoundBits:
    FieldRow("index", Number(step.index), ui);
    FieldRow("word", WordAt(session, step.node), ui);
    FieldRow("bits block", Number(step.node >> 6), ui);
    break;
  default:
    FieldRow("paths in level", Number(step.level_size), ui);
    FieldRow("active entries", Number(step.active_size), ui);
    break;
  }
  ImGui::EndTable();
}

void DrawSimdLanes(const Session &session, const Step &step,
                   const UiState &ui) {
  ImGui::TextWrapped(
      "The 32-bit node mask is broadcast to every byte lane. For each cell, "
      "pshufb picks the mask byte that holds the cell's letter (letter >> "
      "3), pand keeps that letter's bit (1 << (letter & 7)), adding 127 sets "
      "the top bit only if the byte is non-zero, and pmovmskb gathers the 16 "
      "top bits into the cell mask.");
  const MonoFont font(ui);
  if (!ImGui::BeginTable("lanes", BOARD_SIZE + 1,
                         ImGuiTableFlags_SizingFixedFit |
                             ImGuiTableFlags_BordersInnerV |
                             ImGuiTableFlags_RowBg)) {
    return;
  }
  const char *rows[] = {"cell",     "letter", "index", "byte (l>>3)",
                        "bit",      "mask byte", "and",  "match"};
  for (int row = 0; row < 8; ++row) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", rows[row]);
    for (uint32_t c = 0; c < BOARD_SIZE; ++c) {
      ImGui::TableNextColumn();
      const char letter = session.Board()[c];
      const uint32_t index =
          (static_cast<unsigned char>(letter) & ~0x20U) - 'A';
      const bool valid = index < Dictionary::ALPHABET_SIZE;
      const uint32_t byte = valid ? (index >> 3) & 3U : 0;
      const uint32_t bit = valid ? 1U << (index & 7U) : 0;
      const uint32_t mask_byte = (step.mask >> (8 * byte)) & 0xFFU;
      const uint32_t anded = mask_byte & bit;
      switch (row) {
      case 0:
        ImGui::Text("%2u", c);
        break;
      case 1:
        ImGui::Text("%2c", letter);
        break;
      case 2:
        ImGui::Text("%2u", index);
        break;
      case 3:
        ImGui::Text("%2u", byte);
        break;
      case 4:
        ImGui::Text("%02x", bit);
        break;
      case 5:
        ImGui::Text("%02x", mask_byte);
        break;
      case 6:
        ImGui::Text("%02x", anded);
        break;
      default:
        ImGui::TextColored(anded != 0 ? Vec4(COLOUR_MATCH) : Vec4(COLOUR_FAINT),
                           "%2d", anded != 0 ? 1 : 0);
        break;
      }
    }
  }
  ImGui::EndTable();
}

void DrawAccesses(const Session &session, const Step &step,
                  const UiState &ui) {
  if (step.access_count == 0) {
    ImGui::TextDisabled("No memory accesses in this step");
    return;
  }
  const auto &regions = session.Trace().Regions();
  const auto &accesses = session.Trace().Accesses();
  const CacheLevelConfig &l1 = session.Cache().levels[0];
  const uint32_t l1_sets =
      std::max(1U, l1.size_kb * 1024 / CACHE_LINE_BYTES / std::max(1U, l1.ways));

  if (!ImGui::BeginTable("accesses", 8,
                         ImGuiTableFlags_SizingFixedFit |
                             ImGuiTableFlags_RowBg |
                             ImGuiTableFlags_BordersInnerV)) {
    return;
  }
  ImGui::TableSetupColumn("op");
  ImGui::TableSetupColumn("region");
  ImGui::TableSetupColumn("element");
  ImGui::TableSetupColumn("bytes");
  ImGui::TableSetupColumn("line");
  ImGui::TableSetupColumn("served");
  ImGui::TableSetupColumn("cycles");
  ImGui::TableSetupColumn("value");
  ImGui::TableHeadersRow();

  for (uint32_t i = 0; i < step.access_count; ++i) {
    const size_t index = step.first_access + i;
    const Access &access = accesses[index];
    const uint8_t served = session.Served()[index];
    ImGui::TableNextRow();

    ImGui::TableNextColumn();
    if (access.speculative) {
      ImGui::TextColored(Vec4(COLOUR_DROPPED), "store*");
      ImGui::SetItemTooltip("Speculative store: the pointer does not "
                            "advance, so the next iteration overwrites this "
                            "slot. It replaces a branch.");
    } else {
      ImGui::TextUnformatted(access.write ? "store" : "load");
    }

    ImGui::TableNextColumn();
    const Region *region =
        access.region != SolveTrace::NO_REGION ? &regions[access.region]
                                               : nullptr;
    ImGui::TextUnformatted(region != nullptr ? region->name.c_str() : "?");

    ImGui::TableNextColumn();
    if (region != nullptr) {
      const uint32_t element = std::max(1U, region->element);
      if (access.offset % element == 0) {
        ImGui::Text("[%u]", access.offset / element);
      } else {
        ImGui::Text("[%u]+%u", access.offset / element,
                    access.offset % element);
      }
    }

    ImGui::TableNextColumn();
    ImGui::Text("%u", access.size);

    ImGui::TableNextColumn();
    {
      const MonoFont font(ui);
      const uint64_t line = access.address / CACHE_LINE_BYTES;
      ImGui::Text("set %4llu", static_cast<unsigned long long>(line % l1_sets));
      if (ImGui::BeginItemTooltip()) {
        ImGui::Text("address 0x%llx",
                    static_cast<unsigned long long>(access.address));
        ImGui::Text("line    0x%llx (byte %llu of 64)",
                    static_cast<unsigned long long>(line),
                    static_cast<unsigned long long>(access.address %
                                                    CACHE_LINE_BYTES));
        ImGui::Text("L1 set  %llu of %u",
                    static_cast<unsigned long long>(line % l1_sets), l1_sets);
        ImGui::EndTooltip();
      }
    }

    ImGui::TableNextColumn();
    ImGui::TextColored(Vec4(COLOUR_SERVED[served]), "%s",
                       SERVED_NAMES[served]);

    ImGui::TableNextColumn();
    ImGui::Text("%u", session.Latency(served));

    ImGui::TableNextColumn();
    const MonoFont font(ui);
    ImGui::TextUnformatted(Hex(access).c_str());
  }
  ImGui::EndTable();
}

void DrawStep(Session &session, UiState &ui) {
  if (!ImGui::Begin(WINDOW_STEP) || !session.HasTrace()) {
    ImGui::End();
    return;
  }
  const Step &step = session.Current();
  const Phase &phase = session.Phases()[session.PhaseOf(session.CurrentStep())];
  ImGui::Text("Step %zu of %zu", session.CurrentStep() + 1,
              session.Steps().size());
  ImGui::SameLine();
  ImGui::TextColored(Vec4(StageColour(step.kind)), "%s", phase.label.c_str());
  ImGui::SameLine();
  ImGui::TextDisabled("(%s)", KindName(step.kind));
  ImGui::Separator();
  ImGui::TextWrapped("%s", Description(step.kind));
  ImGui::Spacing();

  DrawFields(session, step, ui);

  if (step.kind == StepKind::FilterPath &&
      ImGui::CollapsingHeader("matching_cells(): the 16 SSSE3 lanes")) {
    DrawSimdLanes(session, step, ui);
  }
  if (ImGui::CollapsingHeader("Operations (as written in the source)",
                              ImGuiTreeNodeFlags_DefaultOpen)) {
    for (const char *operation : Operations(step.kind)) {
      ImGui::BulletText("%s", operation);
    }
  }
  if (ImGui::CollapsingHeader("Memory accesses",
                              ImGuiTreeNodeFlags_DefaultOpen)) {
    DrawAccesses(session, step, ui);
  }
  ImGui::End();
}

// ---- Queues ----------------------------------------------------------------

struct RowMarks {
  int read = -1;
  int write = -1;
  bool write_speculative = false;
  int write2 = -1;
  bool write2_speculative = false;
  int done_below = -1; // rows below this were processed earlier
};

template <typename DrawRow>
void DrawBufferTable(const char *id, int valid, const RowMarks &marks,
                     bool scroll, std::initializer_list<const char *> headers,
                     DrawRow &&draw_row) {
  const int rows = std::max({valid, marks.read + 1, marks.write + 1,
                             marks.write2 + 1});
  const ImGuiTableFlags flags = ImGuiTableFlags_ScrollY |
                                ImGuiTableFlags_RowBg |
                                ImGuiTableFlags_SizingFixedFit;
  if (!ImGui::BeginTable(id, static_cast<int>(headers.size()), flags,
                         ImVec2(0, ImGui::GetContentRegionAvail().y))) {
    return;
  }
  ImGui::TableSetupScrollFreeze(0, 1);
  for (const char *header : headers) {
    ImGui::TableSetupColumn(header);
  }
  ImGui::TableHeadersRow();

  const int target = marks.write >= 0 ? marks.write : marks.read;
  ImGuiListClipper clipper;
  clipper.Begin(rows);
  if (scroll && target >= 0) {
    clipper.IncludeItemByIndex(target);
  }
  while (clipper.Step()) {
    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
      ImGui::TableNextRow();
      ImU32 tint = 0;
      if (row == marks.write) {
        tint = marks.write_speculative ? ROW_SPECULATIVE : ROW_WRITE;
      } else if (row == marks.write2) {
        tint = marks.write2_speculative ? ROW_SPECULATIVE : ROW_WRITE;
      } else if (row == marks.read) {
        tint = ROW_READ;
      } else if (row < marks.done_below) {
        tint = ROW_DONE;
      }
      if (tint != 0) {
        ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, tint);
      }
      const bool beyond = row >= valid;
      if (beyond) {
        ImGui::PushStyleColor(ImGuiCol_Text, Vec4(COLOUR_FAINT));
      }
      draw_row(row);
      if (beyond) {
        ImGui::PopStyleColor();
      }
      if (scroll && row == target) {
        ImGui::SetScrollHereY(0.5F);
      }
    }
  }
  ImGui::EndTable();
}

void DrawPathRow(const Session &session, uint16_t region,
                 int row) {
  const auto path = ReadShadow<uint64_t>(session, region,
                                         static_cast<size_t>(row) * 8);
  const auto node = static_cast<uint32_t>(path);
  const auto visited = static_cast<uint16_t>(path >> 48);
  ImGui::TableNextColumn();
  ImGui::Text("%d", row);
  ImGui::TableNextColumn();
  ImGui::Text("%u", node);
  ImGui::TableNextColumn();
  ImGui::TextUnformatted(session.Prefix(node).c_str());
  ImGui::TableNextColumn();
  MiniGrid(visited, COLOUR_PATH, nullptr);
}

void DrawQueues(Session &session, UiState &ui) {
  if (!ImGui::Begin(WINDOW_QUEUES) || !session.HasTrace()) {
    ImGui::End();
    return;
  }
  const Step &step = session.Current();
  const SolveTrace &trace = session.Trace();
  ImGui::Checkbox("Follow current step", &ui.follow_queues);
  HelpMarker("Blue: read by this step. Green: written. Red: speculative "
             "store, the slot is reused because the pointer did not advance. "
             "Grey: already processed in this pass. Faint rows lie past the "
             "end of the valid entries.");
  // Scroll for a few frames after a step change: on the first frame after
  // launch or a layout change, table heights are not settled yet
  if (ui.scrolled_step != session.CurrentStep()) {
    ui.scrolled_step = session.CurrentStep();
    ui.scroll_frames = 3;
  }
  const bool scroll = ui.follow_queues && ui.scroll_frames > 0;
  ui.scroll_frames = std::max(0, ui.scroll_frames - 1);

  RowMarks level_marks;
  RowMarks active_marks;
  RowMarks next_marks;
  RowMarks found_marks;
  switch (step.kind) {
  case StepKind::SeedEdge:
    level_marks.write = static_cast<int>(step.write_index);
    level_marks.write_speculative = !step.kept;
    break;
  case StepKind::FilterPath:
    level_marks.read = static_cast<int>(step.index);
    level_marks.done_below = static_cast<int>(step.index);
    active_marks.write = static_cast<int>(step.write_index);
    active_marks.write_speculative = !step.kept;
    found_marks.write = static_cast<int>(step.found_size) -
                        (step.is_word ? 1 : 0);
    found_marks.write_speculative = !step.is_word;
    break;
  case StepKind::ExpandEntry: {
    level_marks.done_below = static_cast<int>(step.level_size);
    active_marks.read = static_cast<int>(step.index);
    active_marks.done_below = static_cast<int>(step.index);
    active_marks.write2 = static_cast<int>(step.write_index);
    active_marks.write2_speculative = !step.kept;
    const int first = static_cast<int>(step.next_size) - step.emitted;
    next_marks.write = first;
    next_marks.write2 = first + 1;
    next_marks.write2_speculative = step.emitted == 1;
    break;
  }
  case StepKind::DedupCandidate:
    found_marks.read = static_cast<int>(step.index);
    found_marks.write2 = static_cast<int>(step.write_index);
    found_marks.write2_speculative = !step.kept;
    break;
  case StepKind::EmitWord:
  case StepKind::ClearFoundBits:
    found_marks.read = static_cast<int>(step.index);
    break;
  default:
    break;
  }

  const bool in_dedup = step.kind == StepKind::DedupCandidate ||
                        step.kind == StepKind::EmitWord ||
                        step.kind == StepKind::ClearFoundBits;
  if (ImGui::BeginTable("queues", 4,
                        ImGuiTableFlags_Resizable |
                            ImGuiTableFlags_BordersInnerV,
                        ImGui::GetContentRegionAvail())) {
    ImGui::TableSetupColumn("level_");
    ImGui::TableSetupColumn("active_");
    ImGui::TableSetupColumn("next_level_");
    ImGui::TableSetupColumn("found_word_nodes_");
    ImGui::TableNextRow();

    ImGui::TableNextColumn();
    ImGui::Text("level_: %u paths in", step.level_size);
    HelpMarker("This level's paths, 8 bytes each: trie node (bits 0-31), "
               "neighbours of the last cell (32-47), visited cells (48-63).");
    DrawBufferTable("level", static_cast<int>(step.level_size), level_marks,
                    scroll, {"#", "node", "prefix", "visited"},
                    [&](int row) {
                      DrawPathRow(session, step.level_region, row);
                    });

    ImGui::TableNextColumn();
    ImGui::Text("active_: %u entries", step.active_size);
    HelpMarker("Paths that survived Phase A, 16 bytes each: node mask, "
               "first child, visited cells and the keep cells still to "
               "extend into.");
    const uint16_t active = trace.ActiveRegion();
    DrawBufferTable(
        "active", static_cast<int>(step.active_size), active_marks, scroll,
        {"#", "prefix", "keep"}, [&](int row) {
          const size_t offset = static_cast<size_t>(row) * 16;
          const auto first_child =
              ReadShadow<uint32_t>(session, active, offset + 4);
          const auto keep = ReadShadow<uint32_t>(session, active, offset + 12);
          ImGui::TableNextColumn();
          ImGui::Text("%d", row);
          ImGui::TableNextColumn();
          ImGui::TextUnformatted(
              session.Prefix(session.ParentOf(first_child)).c_str());
          ImGui::TableNextColumn();
          MiniGrid(static_cast<uint16_t>(keep), COLOUR_KEEP, nullptr);
        });

    ImGui::TableNextColumn();
    ImGui::Text("next_level_: %u paths out", step.next_size);
    HelpMarker("Paths one cell longer, written by Phase B. After the level, "
               "this buffer and level_ swap.");
    DrawBufferTable("next", static_cast<int>(step.next_size), next_marks,
                    scroll, {"#", "node", "prefix", "visited"},
                    [&](int row) {
                      DrawPathRow(session, step.next_region, row);
                    });

    ImGui::TableNextColumn();
    if (in_dedup) {
      ImGui::Text("found: %u hits, %u unique", step.found_size,
                  step.unique_size);
    } else {
      ImGui::Text("found_word_nodes_: %u hits", step.found_size);
    }
    HelpMarker("Trie nodes of word hits, 4 bytes each, recorded during the "
               "search. After it, they are deduplicated in place: the first "
               "'unique' entries are the words in output order.");
    const uint16_t found = trace.FoundNodesRegion();
    DrawBufferTable("found", static_cast<int>(step.found_size), found_marks,
                    scroll, {"#", "node", "word"}, [&](int row) {
                      const auto node = ReadShadow<uint32_t>(
                          session, found, static_cast<size_t>(row) * 4);
                      ImGui::TableNextColumn();
                      ImGui::Text("%d", row);
                      ImGui::TableNextColumn();
                      ImGui::Text("%u", node);
                      ImGui::TableNextColumn();
                      ImGui::TextUnformatted(WordAt(session, node).c_str());
                    });
    ImGui::EndTable();
  }
  ImGui::End();
}

// ---- Memory ----------------------------------------------------------------

void ServedBar(const RegionStats &stats, float width) {
  const uint64_t total = stats.reads + stats.writes;
  const float height = ImGui::GetTextLineHeight();
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImDrawList *draw = ImGui::GetWindowDrawList();
  float x = origin.x;
  for (uint32_t i = 0; i <= CACHE_LEVELS; ++i) {
    if (total == 0) {
      break;
    }
    const float w = width * static_cast<float>(stats.served[i]) /
                    static_cast<float>(total);
    draw->AddRectFilled(ImVec2(x, origin.y), ImVec2(x + w, origin.y + height),
                        COLOUR_SERVED[i]);
    x += w;
  }
  draw->AddRect(origin, ImVec2(origin.x + width, origin.y + height),
                COLOUR_CELL_BORDER);
  ImGui::Dummy(ImVec2(width, height));
}

void DrawLineMap(const Session &session, uint16_t region_index,
                 const std::vector<uint32_t> &current_lines,
                 const UiState &ui) {
  const Region &region = session.Trace().Regions()[region_index];
  const RegionStats &stats = session.Stats()[region_index];
  const auto &lines = stats.lines;

  std::vector<uint32_t> shown;
  if (!ui.show_untouched_lines) {
    for (uint32_t i = 0; i < lines.size(); ++i) {
      if (lines[i].touches != 0) {
        shown.push_back(i);
      }
    }
  }
  const size_t count = ui.show_untouched_lines ? lines.size() : shown.size();
  if (count == 0) {
    ImGui::TextDisabled("No lines touched yet");
    return;
  }

  const float box = std::round(9.0F * ui.scale);
  const float pitch = box + std::max(1.0F, std::round(ui.scale));
  const int per_row = std::max(
      1, static_cast<int>(ImGui::GetContentRegionAvail().x / pitch));
  const int rows = static_cast<int>((count + per_row - 1) / per_row);
  const float height =
      std::min(static_cast<float>(rows) * pitch, 180.0F * ui.scale) +
      ImGui::GetStyle().WindowPadding.y;

  ImGui::PushID(region_index);
  if (ImGui::BeginChild("map", ImVec2(0, height))) {
    ImDrawList *draw = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetMousePos();
    const bool hovered = ImGui::IsWindowHovered();
    ImGuiListClipper clipper;
    clipper.Begin(rows, pitch);
    while (clipper.Step()) {
      for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        for (int col = 0; col < per_row; ++col) {
          const size_t k = static_cast<size_t>(row) * per_row + col;
          if (k >= count) {
            break;
          }
          const uint32_t line =
              ui.show_untouched_lines ? static_cast<uint32_t>(k) : shown[k];
          const LineStat &stat = lines[line];
          const ImVec2 a(origin.x + static_cast<float>(col) * pitch,
                         origin.y);
          const ImVec2 b(a.x + box, a.y + box);
          draw->AddRectFilled(a, b,
                              stat.touches == 0 ? COLOUR_UNTOUCHED
                                                : COLOUR_SERVED[stat.served]);
          if (std::find(current_lines.begin(), current_lines.end(), line) !=
              current_lines.end()) {
            draw->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1),
                          COLOUR_CURRENT, 0.0F, 0, 2.0F);
          }
          if (hovered && mouse.x >= a.x && mouse.x < a.x + pitch &&
              mouse.y >= a.y && mouse.y < a.y + pitch) {
            const uint64_t base_in_line = region.base % CACHE_LINE_BYTES;
            const int64_t first =
                static_cast<int64_t>(line) * CACHE_LINE_BYTES -
                static_cast<int64_t>(base_in_line);
            const int64_t start = std::max<int64_t>(first, 0);
            const int64_t end = std::min<int64_t>(
                first + CACHE_LINE_BYTES, static_cast<int64_t>(region.bytes));
            const uint32_t element = std::max(1U, region.element);
            ImGui::BeginTooltip();
            ImGui::Text("%s, line %u", region.name.c_str(), line);
            ImGui::Text("bytes %lld-%lld: entries %lld-%lld",
                        static_cast<long long>(start),
                        static_cast<long long>(end - 1),
                        static_cast<long long>(start / element),
                        static_cast<long long>((end - 1) / element));
            if (stat.touches == 0) {
              ImGui::TextDisabled("not touched yet");
            } else {
              ImGui::Text("%u accesses, last served by %s at step %u",
                          stat.touches, SERVED_NAMES[stat.served],
                          stat.last_step + 1);
            }
            ImGui::EndTooltip();
          }
        }
        ImGui::Dummy(ImVec2(static_cast<float>(per_row) * pitch, pitch));
      }
    }
  }
  ImGui::EndChild();
  ImGui::PopID();
}

void DrawMemory(Session &session, UiState &ui) {
  if (!ImGui::Begin(WINDOW_MEMORY) || !session.HasTrace()) {
    ImGui::End();
    return;
  }
  const RegionStats &totals = session.Totals();
  const uint64_t total = totals.reads + totals.writes;
  ImGui::Text("Up to this step: %llu loads, %llu stores (%llu speculative)",
              static_cast<unsigned long long>(totals.reads),
              static_cast<unsigned long long>(totals.writes),
              static_cast<unsigned long long>(totals.speculative));
  ServedBar(totals, ImGui::GetContentRegionAvail().x);
  for (uint32_t i = 0; i <= CACHE_LEVELS; ++i) {
    if (i != 0) {
      ImGui::SameLine();
    }
    const double share =
        total == 0 ? 0.0
                   : 100.0 * static_cast<double>(totals.served[i]) /
                         static_cast<double>(total);
    ImGui::TextColored(Vec4(COLOUR_SERVED[i]), "%s %.1f%%", SERVED_NAMES[i],
                       share);
  }
  ImGui::Text("Latency sum: %llu cycles",
              static_cast<unsigned long long>(totals.cycles));
  HelpMarker("Each access charged its full latency, one after another. Real "
             "cores overlap independent loads and prefetch ahead, so read "
             "this as relative cost, not time.");
  ImGui::SameLine();
  ImGui::Checkbox("Show untouched lines", &ui.show_untouched_lines);

  const auto &regions = session.Trace().Regions();
  const auto &stats = session.Stats();
  if (ImGui::BeginTable("regions", 9,
                        ImGuiTableFlags_SizingFixedFit |
                            ImGuiTableFlags_RowBg |
                            ImGuiTableFlags_BordersInnerV)) {
    ImGui::TableSetupColumn("region");
    ImGui::TableSetupColumn("bytes");
    ImGui::TableSetupColumn("lines used");
    ImGui::TableSetupColumn("loads");
    ImGui::TableSetupColumn("stores");
    for (uint32_t i = 0; i <= CACHE_LEVELS; ++i) {
      ImGui::TableSetupColumn(SERVED_NAMES[i]);
    }
    ImGui::TableHeadersRow();
    for (size_t i = 0; i < regions.size(); ++i) {
      const RegionStats &region_stats = stats[i];
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextUnformatted(regions[i].name.c_str());
      ImGui::TableNextColumn();
      ImGui::Text("%llu", static_cast<unsigned long long>(regions[i].bytes));
      ImGui::TableNextColumn();
      ImGui::Text("%u / %zu", region_stats.lines_touched,
                  region_stats.lines.size());
      ImGui::TableNextColumn();
      ImGui::Text("%llu", static_cast<unsigned long long>(region_stats.reads));
      ImGui::TableNextColumn();
      ImGui::Text("%llu",
                  static_cast<unsigned long long>(region_stats.writes));
      for (uint32_t level = 0; level <= CACHE_LEVELS; ++level) {
        ImGui::TableNextColumn();
        const uint64_t value = region_stats.served[level];
        if (value == 0) {
          ImGui::TextDisabled("-");
        } else {
          ImGui::TextColored(Vec4(COLOUR_SERVED[level]), "%llu",
                             static_cast<unsigned long long>(value));
        }
      }
    }
    ImGui::EndTable();
  }

  // Lines touched by the current step, per region, for the white outline
  std::vector<std::vector<uint32_t>> current(regions.size());
  const Step &step = session.Current();
  for (uint32_t i = 0; i < step.access_count; ++i) {
    const Access &access =
        session.Trace().Accesses()[step.first_access + i];
    if (access.region == SolveTrace::NO_REGION) {
      continue;
    }
    const uint64_t base_in_line =
        (access.address - access.offset) % CACHE_LINE_BYTES;
    for (uint64_t line = (base_in_line + access.offset) / CACHE_LINE_BYTES;
         line <= (base_in_line + access.offset + access.size - 1) /
                     CACHE_LINE_BYTES;
         ++line) {
      current[access.region].push_back(static_cast<uint32_t>(line));
    }
  }

  ImGui::SeparatorText("Cache lines (64 B each, coloured by the level that "
                       "last served them)");
  for (size_t i = 0; i < regions.size(); ++i) {
    const Region &region = regions[i];
    const bool open_by_default =
        region.kind == RegionKind::SolverBuffer ||
        i == session.Trace().NodesRegion();
    char label[96];
    std::snprintf(label, sizeof(label), "%s  (%u of %zu lines)###map%zu",
                  region.name.c_str(), stats[i].lines_touched,
                  stats[i].lines.size(), i);
    if (ImGui::CollapsingHeader(label, open_by_default
                                           ? ImGuiTreeNodeFlags_DefaultOpen
                                           : 0)) {
      DrawLineMap(session, static_cast<uint16_t>(i), current[i], ui);
    }
  }
  ImGui::End();
}

// ---- Timeline --------------------------------------------------------------

void DrawTimeline(Session &session, UiState &ui) {
  if (!ImGui::Begin(WINDOW_TIMELINE) || !session.HasTrace()) {
    ImGui::End();
    return;
  }
  const auto &phases = session.Phases();
  const auto total = static_cast<float>(session.Steps().size());
  const size_t current_phase = session.PhaseOf(session.CurrentStep());
  ImDrawList *draw = ImGui::GetWindowDrawList();

  // Phase strip: drag to scrub through the steps
  const float width = ImGui::GetContentRegionAvail().x;
  const float strip = ImGui::GetFrameHeight();
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("strip", ImVec2(width, strip));
  const bool strip_hovered = ImGui::IsItemHovered();
  if (ImGui::IsItemActive()) {
    const float t =
        std::clamp((ImGui::GetMousePos().x - origin.x) / width, 0.0F, 1.0F);
    session.Seek(static_cast<size_t>(t * (total - 1.0F)));
  }
  for (size_t i = 0; i < phases.size(); ++i) {
    const Phase &phase = phases[i];
    const float x0 =
        origin.x + width * static_cast<float>(phase.first_step) / total;
    const float x1 = std::max(
        x0 + 1.0F,
        origin.x + width * static_cast<float>(phase.last_step + 1) / total);
    ImU32 colour = StageColour(phase.kind);
    if (i != current_phase) {
      colour = (colour & 0x00FFFFFFU) | 0x90000000U;
    }
    draw->AddRectFilled(ImVec2(x0, origin.y), ImVec2(x1, origin.y + strip),
                        colour);
    if (strip_hovered && ImGui::GetMousePos().x >= x0 &&
        ImGui::GetMousePos().x < x1) {
      ImGui::SetTooltip("%s\nsteps %u-%u", phase.label.c_str(),
                        phase.first_step + 1, phase.last_step + 1);
    }
  }
  const float marker =
      origin.x +
      width * (static_cast<float>(session.CurrentStep()) + 0.5F) / total;
  draw->AddLine(ImVec2(marker, origin.y - 2), ImVec2(marker, origin.y + strip + 2),
                COLOUR_CURRENT, 2.0F);

  // Paths per level
  const auto &levels = session.Levels();
  ImGui::Text("Paths per level:");
  ImGui::SameLine();
  Swatch(COLOUR_PATH, "filtered", false);
  ImGui::SameLine();
  Swatch(COLOUR_KEEP, "survived", false);
  ImGui::SameLine();
  Swatch(COLOUR_MATCH, "word hits", false);
  if (levels.empty()) {
    ImGui::End();
    return;
  }
  const ImVec2 chart_origin = ImGui::GetCursorScreenPos();
  const ImVec2 chart_size(ImGui::GetContentRegionAvail().x,
                          std::max(40.0F, ImGui::GetContentRegionAvail().y));
  const float label_height = ImGui::GetTextLineHeightWithSpacing();
  const float bars_height = chart_size.y - label_height;
  uint32_t most = 1;
  for (const LevelSummary &level : levels) {
    most = std::max(most, level.paths);
  }
  const float group = chart_size.x / static_cast<float>(levels.size());
  const float bar = std::min(group * 0.26F, 40.0F * ui.scale);
  const uint8_t current_level = session.Current().level;
  ImGui::InvisibleButton("chart", chart_size);
  const bool chart_hovered = ImGui::IsItemHovered();
  for (size_t i = 0; i < levels.size(); ++i) {
    const LevelSummary &level = levels[i];
    const float x = chart_origin.x + group * static_cast<float>(i) +
                    (group - bar * 3.0F) * 0.5F;
    const float bottom = chart_origin.y + bars_height;
    const std::array<std::pair<uint32_t, ImU32>, 3> values = {{
        {level.paths, COLOUR_PATH},
        {level.survivors, COLOUR_KEEP},
        {level.word_hits, COLOUR_MATCH},
    }};
    for (size_t j = 0; j < values.size(); ++j) {
      const float h = bars_height * static_cast<float>(values[j].first) /
                      static_cast<float>(most);
      const float bx = x + bar * static_cast<float>(j);
      draw->AddRectFilled(ImVec2(bx, bottom - h),
                          ImVec2(bx + bar - 1.0F, bottom), values[j].second);
    }
    char label[48];
    std::snprintf(label, sizeof(label), "L%u: %u", level.level, level.paths);
    const ImVec2 size = ImGui::CalcTextSize(label);
    draw->AddText(ImVec2(x + bar * 1.5F - size.x * 0.5F, bottom + 2.0F),
                  level.level == current_level ? COLOUR_CURRENT : COLOUR_FAINT,
                  label);
    const float gx = chart_origin.x + group * static_cast<float>(i);
    if (chart_hovered && ImGui::GetMousePos().x >= gx &&
        ImGui::GetMousePos().x < gx + group) {
      ImGui::SetTooltip("Level %u (%u-cell paths)\n%u filtered, %u survived "
                        "(%.0f%%), %u word hits\nClick to jump here",
                        level.level, level.level, level.paths,
                        level.survivors,
                        level.paths == 0
                            ? 0.0
                            : 100.0 * level.survivors / level.paths,
                        level.word_hits);
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        session.Seek(level.first_step);
      }
    }
  }
  ImGui::End();
}

// ---- Layout ----------------------------------------------------------------

void BuildLayout(ImGuiID dockspace) {
  ImGui::DockBuilderRemoveNode(dockspace);
  ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);

  ImGuiID centre = dockspace;
  const ImGuiID bottom = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down,
                                                     0.2F, nullptr, &centre);
  ImGuiID left = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, 0.22F,
                                             nullptr, &centre);
  ImGuiID right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, 0.5F,
                                              nullptr, &centre);
  const ImGuiID left_bottom = ImGui::DockBuilderSplitNode(
      left, ImGuiDir_Down, 0.38F, nullptr, &left);
  const ImGuiID right_bottom = ImGui::DockBuilderSplitNode(
      right, ImGuiDir_Down, 0.55F, nullptr, &right);
  const ImGuiID centre_bottom = ImGui::DockBuilderSplitNode(
      centre, ImGuiDir_Down, 0.5F, nullptr, &centre);

  ImGui::DockBuilderDockWindow(WINDOW_CONTROLS, left);
  ImGui::DockBuilderDockWindow(WINDOW_CACHE, left_bottom);
  ImGui::DockBuilderDockWindow(WINDOW_BOARD, centre);
  ImGui::DockBuilderDockWindow(WINDOW_STEP, centre_bottom);
  ImGui::DockBuilderDockWindow(WINDOW_QUEUES, right);
  ImGui::DockBuilderDockWindow(WINDOW_MEMORY, right_bottom);
  ImGui::DockBuilderDockWindow(WINDOW_TIMELINE, bottom);
  ImGui::DockBuilderFinish(dockspace);
}
} // namespace

void DrawUi(Session &session, UiState &ui) {
  const ImGuiID dockspace =
      ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport());
  if (!ui.layout_checked) {
    ui.layout_checked = true;
    const ImGuiDockNode *node = ImGui::DockBuilderGetNode(dockspace);
    if (node == nullptr || !node->IsSplitNode()) {
      BuildLayout(dockspace);
    }
  }

  HandleShortcuts(session, ui);
  AdvancePlayback(session, ui);

  DrawControls(session, ui);
  DrawCache(session, ui);
  DrawBoard(session, ui);
  DrawStep(session, ui);
  DrawQueues(session, ui);
  DrawMemory(session, ui);
  DrawTimeline(session, ui);
}
