# SPDX-License-Identifier: GPL-3.0-or-later
# Platform-independent half of the Lichii VR port (Quest, PC VR, Steam Frame): mode switching,
# controller mapping, performance presets. No OpenXR, Vulkan or Android dependencies.
add_library(xr_common STATIC
    emu_bridge.h
    input_mode_manager.cpp
    input_mode_manager.h
    perf_presets.cpp
    perf_presets.h
    switch_pad.h
    touch_mapper.cpp
    touch_mapper.h
)
target_include_directories(xr_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_features(xr_common PUBLIC cxx_std_17)
