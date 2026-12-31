cmake_minimum_required(VERSION 3.22.1)
project(a840lab LANGUAGES CXX)

add_library(a840lab SHARED a840_vulkan_lab.cpp)
target_compile_features(a840lab PRIVATE cxx_std_17)
target_compile_options(a840lab PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)

find_library(VULKAN_LIB vulkan REQUIRED)
find_library(LOG_LIB log REQUIRED)
find_library(ANDROID_LIB android REQUIRED)

target_link_libraries(a840lab PRIVATE \${vulkan-lib} \${log-lib} \${android-lib})
