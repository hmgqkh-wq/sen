cmake_minimum_required(VERSION 3.22.1)
project(a840lab LANGUAGES C CXX)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/adrenotools/CMakeLists.txt")
    message(FATAL_ERROR "Pinned libadrenotools source missing. Run the A840 Shader Lab workflow dependency step.")
endif()
add_subdirectory(adrenotools)

add_library(a840lab SHARED a840_vulkan_lab.cpp)
target_compile_features(a840lab PRIVATE cxx_std_17)
target_compile_options(a840lab PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
find_library(LOG_LIB log REQUIRED)
find_library(ANDROID_LIB android REQUIRED)
# Vulkan entry points are dynamically dispatched through the chosen loader.
# Do not link the test library against the system libvulkan.so.
target_link_libraries(a840lab PRIVATE adrenotools ${LOG_LIB} ${ANDROID_LIB} ${CMAKE_DL_LIBS})

# AdrenoTools resolves its hook libraries from ApplicationInfo.nativeLibraryDir.
if(DEFINED A840_JNI_LIBS_DIR)
    set(HOOK_DIR "${A840_JNI_LIBS_DIR}/${ANDROID_ABI}")
    foreach(target hook_impl main_hook file_redirect_hook gsl_alloc_hook)
        set_target_properties(${target} PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${HOOK_DIR}")
    endforeach()
    add_dependencies(a840lab hook_impl main_hook file_redirect_hook gsl_alloc_hook)
endif()
