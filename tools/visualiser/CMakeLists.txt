include(FetchContent)

# Dear ImGui (docking branch) and GLFW for the window and input
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.91.9b-docking
    GIT_SHALLOW 1
)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
    GIT_SHALLOW 1
)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(imgui glfw)

find_package(OpenGL REQUIRED)

# ImGui has no CMake project of its own
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui SYSTEM PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui PUBLIC glfw OpenGL::GL)

# Third-party code: keep the project's -Wall -Wextra output to our own files
target_compile_options(imgui PRIVATE -w)
target_compile_options(glfw PRIVATE -w)

set(VISUALISER_NAME "BoggleVisualiser")
add_executable(${VISUALISER_NAME}
    main.cpp
    CacheModel.cpp
    Session.cpp
    Panels.cpp
)

target_link_libraries(${VISUALISER_NAME} PRIVATE
    ${LIBRARY_PREFIX}::Dictionary
    ${LIBRARY_PREFIX}::BoggleBoard
    ${LIBRARY_PREFIX}::BoggleSolver
    imgui
)

target_compile_definitions(${VISUALISER_NAME} PRIVATE
    BOGGLE_RESOURCES_DIR="${CMAKE_SOURCE_DIR}/resources"
)

set_target_properties(${VISUALISER_NAME} PROPERTIES
    DEBUG_POSTFIX "_Debug"
    RELEASE_POSTFIX "_Release"
    RELWITHDEBINFO_POSTFIX "_RelWithDebInfo"
    MINSIZEREL_POSTFIX "_MinSizeRel"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/visualiser"
)
