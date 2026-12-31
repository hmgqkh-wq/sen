cmake_minimum_required(VERSION 3.22)
project(RIFT_A840 VERSION 0.1.0 LANGUAGES CXX)

option(RIFT_BUILD_TESTS "Build RIFT host tests" ON)
option(RIFT_BUILD_TOOLS "Build RIFT host tools" ON)

add_library(rift_core STATIC
    src/ir/ir.cpp
    src/ir/passes.cpp
    src/platform/kgsl_probe.cpp)

add_library(RIFT::Core ALIAS rift_core)

target_include_directories(rift_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(rift_core PUBLIC cxx_std_20)
set_target_properties(rift_core PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
    POSITION_INDEPENDENT_CODE YES)

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(rift_core PRIVATE
        -Wall -Wextra -Wpedantic -Werror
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
        tests/test_ir.cpp
        tests/test_optimizer.cpp
        tests/test_ring_buffer.cpp
        tests/test_kgsl_probe.cpp)
    target_link_libraries(rift-tests PRIVATE RIFT::Core Threads::Threads)
    target_include_directories(rift-tests PRIVATE tests)
    target_compile_features(rift-tests PRIVATE cxx_std_20)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(rift-tests PRIVATE
            -Wall -Wextra -Wpedantic -Werror
            -Wshadow -Wconversion -Wsign-conversion)
    endif()
    add_test(NAME rift-tests COMMAND rift-tests)
endif()
