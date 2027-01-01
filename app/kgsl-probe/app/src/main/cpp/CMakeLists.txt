cmake_minimum_required(VERSION 3.22)
project(rift_probe_jni LANGUAGES CXX)

get_filename_component(RIFT_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../../../" ABSOLUTE)
set(RIFT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(RIFT_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory("${RIFT_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/rift-core")

find_library(VULKAN_LIBRARY vulkan REQUIRED)

add_library(rift_probe SHARED native_probe.cpp vulkan_probe.cpp)
target_compile_features(rift_probe PRIVATE cxx_std_20)
target_compile_options(rift_probe PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_link_libraries(rift_probe PRIVATE RIFT::Spirv RIFT::Core log ${VULKAN_LIBRARY})
