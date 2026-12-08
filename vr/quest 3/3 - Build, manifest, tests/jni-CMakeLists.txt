# SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-License-Identifier: GPL-3.0-or-later

add_library(lichii-android SHARED
    emu_window/emu_window.cpp
    emu_window/emu_window.h
    native.cpp
    native.h
    native_config.cpp
    native_freedreno.cpp
    android_settings.cpp
    game_metadata.cpp
    native_log.cpp
    android_config.cpp
    android_config.h
    native_input.cpp
    native_post_processing.cpp
)

set_property(TARGET lichii-android PROPERTY IMPORTED_LOCATION ${FFmpeg_LIBRARY_DIR})

target_link_libraries(lichii-android PRIVATE audio_core common core input_common frontend_common video_core)
target_link_libraries(lichii-android PRIVATE android camera2ndk EGL glad jnigraphics log GLESv2)
if (ARCHITECTURE_arm64)
    target_link_libraries(lichii-android PRIVATE adrenotools)
endif()

target_link_libraries(lichii-android PRIVATE ${FFmpeg_LIBRARIES} OpenSSL::SSL cpp-jwt::cpp-jwt)
if (ENABLE_UPDATE_CHECKER)
    target_compile_definitions(lichii-android PUBLIC ENABLE_UPDATE_CHECKER)
endif()

set(CPACK_PACKAGE_EXECUTABLES ${CPACK_PACKAGE_EXECUTABLES} lichii-android)

target_link_options(lichii-android PRIVATE "-Wl,-Bsymbolic")

# Meta Quest support (quest Gradle flavor passes -DLICHII_QUEST=ON).
option(LICHII_QUEST "Build the Meta Quest OpenXR host into lichii-android" OFF)
if (LICHII_QUEST)
    # Headers + libopenxr_loader.so come from the openxr_loader_for_android AAR via Prefab.
    find_package(OpenXR REQUIRED CONFIG)
    target_sources(lichii-android PRIVATE
        quest/input_mode_manager.cpp
        quest/touch_mapper.cpp
        quest/perf_presets.cpp
        quest/lichii_bridge.cpp
        quest/xr_app.cpp
        quest/quest_jni.cpp
    )
    target_include_directories(lichii-android PRIVATE quest)
    target_compile_definitions(lichii-android PRIVATE LICHII_QUEST)
    target_link_libraries(lichii-android PRIVATE OpenXR::openxr_loader)
endif()
