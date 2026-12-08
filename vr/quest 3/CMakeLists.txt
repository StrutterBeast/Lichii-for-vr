# Lichii Quest port layer.
# Add to Lichii's Android build with:  add_subdirectory(path/to/lichii-quest)
# and link `lichii_quest` into the library Lichii's Android app loads.
cmake_minimum_required(VERSION 3.22)
project(lichii_quest CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Platform-independent logic (also built for desktop unit tests).
add_library(lichii_quest_core STATIC
    core/input_mode_manager.cpp
    core/touch_mapper.cpp
    core/perf_presets.cpp
)
target_include_directories(lichii_quest_core PUBLIC core)

if(ANDROID)
    # OpenXR: Khronos loader 1.0.34+ (the openxr_loader_for_android AAR provides it as a
    # prefab package; enable `buildFeatures { prefab true }` in Gradle).
    find_package(OpenXR REQUIRED CONFIG)
    find_package(Vulkan REQUIRED)

    add_library(lichii_quest SHARED
        xr/xr_app.cpp
        xr/jni_entry.cpp
        xr/lichii_bridge_template.cpp   # replace with your filled-in copy inside Lichii
    )
    target_link_libraries(lichii_quest PRIVATE
        lichii_quest_core
        OpenXR::openxr_loader
        Vulkan::Vulkan
        android
        log
    )
    # Quest 2 / 3 / 3S are all ARM64 (Snapdragon XR2 family).
    target_compile_options(lichii_quest PRIVATE -O2 -march=armv8.2-a)
else()
    enable_testing()
    add_executable(test_core tests/test_core.cpp)
    target_link_libraries(test_core PRIVATE lichii_quest_core)
    add_test(NAME core COMMAND test_core)
endif()
