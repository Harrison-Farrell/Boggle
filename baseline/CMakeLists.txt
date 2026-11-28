add_subdirectory(BoggleBoard)
add_subdirectory(Dictionary)
add_subdirectory(BoggleSolver)

find_package(Threads REQUIRED)
add_executable(SolveBoggleBoardBaseline main.cpp)
target_link_libraries(SolveBoggleBoardBaseline PRIVATE BaselineBoggleSolver Threads::Threads)
set_target_properties(SolveBoggleBoardBaseline PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/app"
)
