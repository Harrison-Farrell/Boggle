add_library(BaselineDictionary STATIC Dictionary.cpp)
target_include_directories(BaselineDictionary PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../..")
