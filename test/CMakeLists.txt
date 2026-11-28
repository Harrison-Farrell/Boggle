AddTests(test_Dictionary)
AddTests(test_BoggleBoard)
AddTests(test_BoggleSolver)
AddTests(test_CompactTrie)
AddTests(test_SolveTrace)
target_compile_definitions(test_SolveTrace PRIVATE
    BOGGLE_RESOURCES_DIR="${CMAKE_SOURCE_DIR}/resources")
