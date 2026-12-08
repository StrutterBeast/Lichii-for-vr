# Lichii Quest port layer

This adds Meta Quest support to the Lichii Switch / Switch 2 emulator. It includes no games, keys or firmware. As with Lichii itself, you dump those from your own console.

It targets Quest 2, Quest Pro, Quest 3 and Quest 3S through standard OpenXR, which Meta recommends for native apps, with the Khronos Android loader 1.0.34 or newer.

## What it does

**Two modes that switch automatically**

| You do this | It goes to | What you see |
|---|---|---|
| Press anything on a Bluetooth/USB gamepad | **Flat mode** | Big cinema screen 3 m away. The gamepad drives player 1 through Lichii's normal Android input. |
| Pick up the Touch controllers (move them, rest a thumb, touch a trigger) | **VR mode** | Closer 1.5 m screen, Touch controls, rumble on the controllers, right-controller motion controls |
| Unplug the gamepad while in Flat mode | VR mode right away | |
| Nothing usable, or the Quest system menu is open | Game pauses | |

A 0.75 s dwell stops it flipping back and forth if you touch both. The screen re-centres in front of you on every switch. A setting can lock either mode (`setModeLock`).

**Touch → Switch controls**

| Touch | Switch |
|---|---|
| A / B (right) | A / B |
| X / Y (left) | X / Y |
| Right / left trigger | ZR / ZL |
| Right / left grip | R / L |
| Sticks + clicks | Sticks + L3 / R3 |
| Menu (tap) | + |
| Hold Menu + left stick | D-pad |
| Hold Menu + X | − |
| Hold Menu + A | Home |
| Hold Menu + B | Capture |
| Hold Menu + Y | Re-centre the screen |
| Tilt the right controller | Gyro (motion controls) |

**Performance presets (for weak hardware)**

| Preset | Default on | Game resolution | Upscale | Headset refresh |
|---|---|---|---|---|
| Potato | Quest 2 / unknown | 0.5x | FSR | 72 Hz |
| Low | Quest 3S, Quest Pro | 0.75x | FSR | 72 Hz |
| Balanced | Quest 3 | 1x | — | 72 Hz |
| High | (opt-in) | 1x | — | 90 Hz |

Every preset uses async shaders, a disk shader cache, GPU ASTC decoding (Quest GPUs decode ASTC natively), normal GPU accuracy, no AA and audio stretching. The CPU is held at sustained-high on every preset, because emulation is CPU-bound.

The port draws one flat layer and no 3D environment, so the headset's GPU time goes almost entirely to the game.

The **governor** watches game frame time. If the game stays over budget for 2 s, it drops one preset. After 12 s of comfortable headroom, it climbs back, but never above the user's max (`setMaxPreset`).

## Layout

```
core/      Pure C++17 logic: mode switching, Touch mapping, presets, governor (unit-tested)
xr/        OpenXR host (xr_app.cpp), JNI entry, EmuBridge interface, Lichii bridge TEMPLATE
android/   QuestBridge.kt (gamepad detection + JNI), manifest additions
tests/     Desktop tests:  cmake -S . -B build && cmake --build build && ./build/test_core
```

## Wiring it into Lichii (what's left)

The `core/` logic is built and tested. `xr/` is complete OpenXR code but hasn't been compiled against the OpenXR/Vulkan headers or run on a headset yet. Integration means filling in `xr/lichii_bridge_template.cpp` against the Lichii revision you're building:

1. **Shared Vulkan device (biggest job).** OpenXR has to create the Vulkan instance/device, so Lichii's Vulkan backend must accept an external device and render offscreen instead of to an Android surface.
2. **Presentation hook.** In `RecordPresent`, run Lichii's FSR/bilinear scaling from the latest game frame into the headset's screen image.
3. **Input.** In `SetPadState`, map `lq::BTN_*` + sticks + motion onto Lichii's virtual Android controller. In `GetRumble`, read vibration back.
4. **Pause and settings.** Hook up `SetPaused` and `ApplySettings`. Keep pause reasons (port, user) in one shared mask, and call `ApplyPendingSettings()` from Lichii's renderer thread at a frame boundary; settings the GPU thread reads continuously are only applied on the next boot. **Check every setting key** in `core/perf_presets.cpp` against Lichii's `common/settings.h`. The names follow the yuzu/Eden lineage and may differ.
5. **Build.** Add `android/quest-proguard-rules.pro` to the release `proguardFiles` (native code calls `QuestBridge.onHostTerminated()` by name; R8 would strip it). Set `QuestBridge.onHostTerminated` to fall back to Lichii's normal render path. Add a `quest` product flavor: merge `AndroidManifest_quest_additions.xml`, add the `org.khronos.openxr:openxr_loader_for_android` AAR with prefab enabled, `add_subdirectory` this folder, and use `QuestBridge` from the emulation activity (usage is in the Kotlin file's header comment).
6. **Test on device:** Quest 2 first, since if it runs there it runs everywhere. Then confirm gyro direction (`touch_mapper.cpp` has a note), rumble strength and the mode switch.

## License

Lichii is GPL-3.0. Anything built into it and distributed has to be GPL-3.0 too, with source available.
