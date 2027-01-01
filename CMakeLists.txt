cmake_minimum_required(VERSION 3.22)
project(RIFT_A840 VERSION 0.2.0 LANGUAGES CXX)

include(FetchContent)

option(RIFT_BUILD_TESTS "Build RIFT host tests" ON)
option(RIFT_BUILD_TOOLS "Build RIFT host tools" ON)
option(RIFT_BUILD_FUZZERS "Build Clang libFuzzer targets (host only)" OFF)

set(SPIRV_HEADERS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_HEADERS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
 spirv_headers
 GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Headers.git
 GIT_TAG ce4f29cd5a7b810166292fcf2bb0f7fb9918c60e
 GIT_SHALLOW FALSE
)
FetchContent_MakeAvailable(spirv_headers)

set(SPIRV-Headers_SOURCE_DIR "${spirv_headers_SOURCE_DIR}")
set(SPIRV_TOOLS_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(SPIRV_SKIP_EXECUTABLES ON CACHE BOOL "" FORCE)
set(SPIRV_SKIP_TESTS ON CACHE BOOL "" FORCE)
set(SPIRV_WERROR OFF CACHE BOOL "" FORCE)
set(SPIRV_CHECK_CONTEXT OFF CACHE BOOL "" FORCE)
set(SKIP_SPIRV_TOOLS_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(
 spirv_tools
 GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Tools.git
 GIT_TAG 4276f839c27e956aa71fe0e509b149070c3bfcfa
 GIT_SHALLOW FALSE
)
FetchContent_MakeAvailable(spirv_tools)

add_library(rift_core STATIC
 src/ir/ir.cpp
 src/ir/passes.cpp
 src/ir/cfg.cpp
 src/ir/cfg_passes.cpp
 src/ir/uniformity.cpp
 src/platform/kgsl_probe.cpp
 src/platform/kgsl_memory.cpp
 src/platform/kgsl_context.cpp
 src/platform/adreno_pm4.cpp
 src/platform/adreno_profile.cpp
 src/backend/a840_scalar_backend.cpp
 src/runtime/execution_graph.cpp
)
add_library(RIFT::Core ALIAS rift_core)
target_include_directories(rift_core PUBLIC
 $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(rift_core PUBLIC cxx_std_20)
set_target_properties(rift_core PROPERTIES
 CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES
 CXX_EXTENSIONS NO POSITION_INDEPENDENT_CODE YES
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
 target_compile_options(rift_core PRIVATE -Wall -Wextra -Wpedantic -Werror
  -Wshadow -Wconversion -Wsign-conversion)
endif()

add_library(rift_spirv STATIC src/spirv/module.cpp src/spirv/lower.cpp src/spirv/lower_cfg.cpp src/spirv/emit_cfg.cpp src/spirv/compile_cfg.cpp src/spirv/memory_dependencies.cpp src/spirv/a840_candidate.cpp)
add_library(RIFT::Spirv ALIAS rift_spirv)
target_include_directories(rift_spirv PUBLIC
 $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_include_directories(rift_spirv PRIVATE "${spirv_headers_SOURCE_DIR}/include")
target_compile_features(rift_spirv PUBLIC cxx_std_20)
target_link_libraries(rift_spirv PUBLIC RIFT::Core SPIRV-Tools-static)
set_target_properties(rift_spirv PROPERTIES
 CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES
 CXX_EXTENSIONS NO POSITION_INDEPENDENT_CODE YES
)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
 target_compile_options(rift_spirv PRIVATE -Wall -Wextra -Wpedantic -Werror
  -Wshadow -Wconversion -Wsign-conversion)
endif()

if(RIFT_BUILD_TOOLS AND NOT ANDROID)
 add_executable(rift-inspect tools/rift-inspect/main.cpp)
 target_link_libraries(rift-inspect PRIVATE RIFT::Core)
 target_compile_features(rift-inspect PRIVATE cxx_std_20)
endif()

if(RIFT_BUILD_TESTS AND NOT ANDROID)
 include(CTest)
 find_package(Threads REQUIRED)
 add_executable(rift-tests
  tests/main.cpp
  tests/test_ir_cfg.cpp
  tests/test_uniformity.cpp
  tests/test_execution_graph.cpp
  tests/test_ir.cpp
  tests/test_optimizer.cpp
  tests/test_ir_typed.cpp
  tests/test_ring_buffer.cpp
  tests/test_kgsl_probe.cpp
  tests/test_kgsl_memory.cpp
  tests/test_kgsl_context.cpp
  tests/test_adreno_pm4.cpp
  tests/test_adreno_profile.cpp
  tests/test_a840_backend.cpp
  tests/test_spirv.cpp
  tests/test_vulkan_probe_shader.cpp
  tests/test_spirv_lower.cpp
  tests/test_spirv_cfg.cpp
  tests/test_spirv_memory_dependencies.cpp
  tests/test_a840_spirv_candidate.cpp
 )
 target_link_libraries(rift-tests PRIVATE RIFT::Core RIFT::Spirv Threads::Threads)
 target_include_directories(rift-tests PRIVATE tests "${spirv_headers_SOURCE_DIR}/include")
 target_compile_features(rift-tests PRIVATE cxx_std_20)
 if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(rift-tests PRIVATE -Wall -Wextra -Wpedantic -Werror
   -Wshadow -Wconversion -Wsign-conversion)
 endif()
 add_test(NAME rift-tests COMMAND rift-tests)
endif()

if(RIFT_BUILD_FUZZERS AND NOT ANDROID)
 if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  message(FATAL_ERROR "RIFT_BUILD_FUZZERS requires Clang with libFuzzer support")
 endif()

 # Keep the production RIFT::Core uninstrumented. Build a dedicated copy of
 # the in-tree IR/CFG implementation so libFuzzer can guide mutations through
 # verify_cfg, CFG DCE and uniformity analysis as well as through the SPIR-V adapter.
 add_library(rift_core_fuzz STATIC
  src/ir/ir.cpp
  src/ir/passes.cpp
  src/ir/cfg.cpp
  src/ir/cfg_passes.cpp
  src/ir/uniformity.cpp
 )
 target_include_directories(rift_core_fuzz PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
 target_compile_features(rift_core_fuzz PUBLIC cxx_std_20)
 set_target_properties(rift_core_fuzz PROPERTIES
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES
  CXX_EXTENSIONS NO POSITION_INDEPENDENT_CODE YES)
 target_compile_options(rift_core_fuzz PRIVATE
  -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer
  -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wsign-conversion)

 # Compile the RIFT SPIR-V adapter itself with libFuzzer coverage. Keep the
 # ordinary RIFT::Spirv library unmodified so tests and Android use the normal
 # production build; only the dedicated fuzz binary links these instrumented copies.
 add_library(rift_spirv_fuzz STATIC
  src/spirv/module.cpp
  src/spirv/lower.cpp
  src/spirv/lower_cfg.cpp
  src/spirv/emit_cfg.cpp
  src/spirv/compile_cfg.cpp
  src/spirv/memory_dependencies.cpp
 )
 target_include_directories(rift_spirv_fuzz PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
 target_include_directories(rift_spirv_fuzz PRIVATE
  "${spirv_headers_SOURCE_DIR}/include")
 target_compile_features(rift_spirv_fuzz PUBLIC cxx_std_20)
 target_link_libraries(rift_spirv_fuzz PUBLIC rift_core_fuzz SPIRV-Tools-static)
 set_target_properties(rift_spirv_fuzz PROPERTIES
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES
  CXX_EXTENSIONS NO POSITION_INDEPENDENT_CODE YES)
 target_compile_options(rift_spirv_fuzz PRIVATE
  -fsanitize=fuzzer-no-link,address,undefined -fno-omit-frame-pointer
  -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wsign-conversion)

 add_executable(rift-fuzz-spirv tests/fuzz_spirv.cpp)
 target_link_libraries(rift-fuzz-spirv PRIVATE rift_spirv_fuzz)
 target_compile_features(rift-fuzz-spirv PRIVATE cxx_std_20)
 target_compile_options(rift-fuzz-spirv PRIVATE
  -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer
  -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion -Wsign-conversion)
 target_link_options(rift-fuzz-spirv PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

option(RIFT_BUILD_ANDROID_ICD "Build the host-loadable Android RIFT Vulkan ICD proxy" OFF)
if(ANDROID AND RIFT_BUILD_ANDROID_ICD)
 add_library(rift_android_icd SHARED src/icd/android_proxy.cpp)
 target_include_directories(rift_android_icd PRIVATE include)
 target_compile_features(rift_android_icd PRIVATE cxx_std_20)
 target_compile_options(rift_android_icd PRIVATE -Wall -Wextra -Wpedantic -Werror
  -Wshadow -Wconversion -Wsign-conversion)
 target_link_libraries(rift_android_icd PRIVATE ${CMAKE_DL_LIBS} log)
 set_target_properties(rift_android_icd PROPERTIES
  OUTPUT_NAME "vulkan_rift"
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN YES
  CXX_STANDARD 20 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
endif()
