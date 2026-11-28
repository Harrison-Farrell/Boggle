// Steps through BoggleSolver's search one stage at a time and shows the
// board, the solver's buffers and the memory each step touches.
//
// Usage: BoggleVisualiser [dictionary file] [seed] [step]

// system includes
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

// external includes
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

// local includes
#include "Panels.h"
#include "Session.h"

namespace {
constexpr int WINDOW_WIDTH = 1700;
constexpr int WINDOW_HEIGHT = 1000;
constexpr float BASE_FONT_SIZE = 16.0F;
constexpr float MONO_FONT_SIZE = 15.0F;
constexpr float BOARD_FONT_SIZE = 56.0F;

#if defined(_WIN32)
constexpr std::array<const char *, 1> UI_FONTS = {
    "C:/Windows/Fonts/segoeui.ttf"};
constexpr std::array<const char *, 1> MONO_FONTS = {
    "C:/Windows/Fonts/consola.ttf"};
constexpr std::array<const char *, 1> BOARD_FONTS = {
    "C:/Windows/Fonts/seguisb.ttf"};
#else
constexpr std::array<const char *, 2> UI_FONTS = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/TTF/DejaVuSans.ttf"};
constexpr std::array<const char *, 2> MONO_FONTS = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
    "/usr/share/fonts/TTF/DejaVuSansMono.ttf"};
constexpr std::array<const char *, 2> BOARD_FONTS = {
    "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"};
#endif

/// @brief Loads the first font file that exists, or returns nullptr
template <size_t N>
ImFont *LoadFont(const std::array<const char *, N> &candidates, float size) {
  for (const char *path : candidates) {
    if (std::filesystem::exists(path)) {
      return ImGui::GetIO().Fonts->AddFontFromFileTTF(path, size);
    }
  }
  return nullptr;
}

void LoadFonts(UiState &ui) {
  ImGuiIO &io = ImGui::GetIO();
  // The first font added is the default
  if (LoadFont(UI_FONTS, BASE_FONT_SIZE * ui.scale) == nullptr) {
    ImFontConfig config;
    config.SizePixels = 13.0F * ui.scale;
    io.Fonts->AddFontDefault(&config);
  }
  ui.mono = LoadFont(MONO_FONTS, MONO_FONT_SIZE * ui.scale);
  ui.large = LoadFont(BOARD_FONTS, BOARD_FONT_SIZE * ui.scale);
}

void ApplyStyle(float scale) {
  ImGui::StyleColorsDark();
  ImGuiStyle &style = ImGui::GetStyle();
  style.WindowRounding = 4.0F;
  style.FrameRounding = 3.0F;
  style.TabRounding = 3.0F;
  style.ScaleAllSizes(scale);
}

void GlfwError(int code, const char *description) {
  std::fprintf(stderr, "GLFW error %d: %s\n", code, description);
}
} // namespace

int main(int argc, char **argv) {
  glfwSetErrorCallback(GlfwError);
  if (glfwInit() == GLFW_FALSE) {
    return EXIT_FAILURE;
  }

  glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
  glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
  glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#if defined(__APPLE__)
  glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif
  GLFWwindow *window = glfwCreateWindow(
      WINDOW_WIDTH, WINDOW_HEIGHT, "Boggle Solver Visualiser", nullptr,
      nullptr);
  if (window == nullptr) {
    glfwTerminate();
    return EXIT_FAILURE;
  }
  glfwMakeContextCurrent(window);
  glfwSwapInterval(1);

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;

  UiState ui;
  float scale_y = 1.0F;
  glfwGetWindowContentScale(window, &ui.scale, &scale_y);
  ApplyStyle(ui.scale);
  LoadFonts(ui);

  ImGui_ImplGlfw_InitForOpenGL(window, true);
  ImGui_ImplOpenGL3_Init("#version 330");

  // Dictionary and board from the command line, or the 2,000-word list
  Session session;
  std::string dictionary =
      std::string(BOGGLE_RESOURCES_DIR) + "/basic_english_words_2000.txt";
  if (argc > 1) {
    dictionary = argv[1];
  }
  if (argc > 2) {
    ui.seed = std::atoi(argv[2]);
  }
  if (!session.LoadDictionary(dictionary)) {
    ui.status = "Could not read " + dictionary;
  }
  session.SetSeededBoard(static_cast<uint32_t>(ui.seed),
                         static_cast<uint32_t>(ui.board_number));
  if (argc > 3) {
    session.Seek(static_cast<size_t>(std::max(0, std::atoi(argv[3]) - 1)));
  }

  while (glfwWindowShouldClose(window) == GLFW_FALSE) {
    glfwPollEvents();
    if (glfwGetWindowAttrib(window, GLFW_ICONIFIED) != 0) {
      glfwWaitEventsTimeout(0.1);
      continue;
    }

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    DrawUi(session, ui);
    ImGui::Render();

    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    glViewport(0, 0, width, height);
    glClearColor(0.09F, 0.10F, 0.12F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glfwSwapBuffers(window);
  }

  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();
  glfwDestroyWindow(window);
  glfwTerminate();
  return EXIT_SUCCESS;
}
