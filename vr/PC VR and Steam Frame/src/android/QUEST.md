# Lichii for Meta Quest

The `quest` build flavor runs Lichii on Quest 2, Quest Pro, Quest 3 and Quest 3S. The game list opens as a normal 2D panel in Quest Home. Starting a game switches the headset to immersive mode with the game on a big virtual screen.

Lichii ships no games, keys or firmware. Dump your own.

## Build

The Quest port is delivered as a patch on top of the Lichii source tree. Apply it first: without it
there is no `quest` flavor and none of the files below exist.

```
cd <lichii source root>
git am /path/to/lichii-vr-all-in-one.patch      # or: git apply --index /path/to/lichii-vr-all-in-one.patch
```

`lichii-vr-all-in-one.patch` contains this Quest port and the PC VR / Steam Frame port (that half
is only compiled with `LICHII_XR=ON`). Apply it to a tree that does not have either part yet; to
add only the PC VR half to a tree that already has the Quest port, use
`lichii-pcvr-steamframe.patch` instead.

Then build the APK:

```
cd src/android
./gradlew assembleQuestRelease        # or assembleQuestDebug
adb install app/build/outputs/apk/quest/release/*.apk
```

The quest flavor is ARM64 only, uses minSdk 32 and targetSdk 34, and installs as `<app id>.quest` next to the phone build. It pulls in the Khronos OpenXR loader `org.khronos.openxr:openxr_loader_for_android:1.1.47` through Prefab.

## Playing

| Do this | Mode | Result |
|---|---|---|
| Press anything on a Bluetooth/USB gamepad | Flat | Big cinema screen 3 m away; the gamepad is player 1, using your normal Lichii controller setup |
| Pick up the Touch controllers | VR | Closer 1.5 m screen, Touch controls, rumble, right-controller motion |
| Unplug the gamepad | VR right away | |
| Open the Quest menu, or have no controller | Paused | |

**Touch → Switch:** A/B/X/Y match their labels. Triggers are ZR/ZL, grips are R/L, sticks and stick clicks map directly, and a Menu tap is **+**. Hold Menu for the buttons Touch doesn't have:

| Hold Menu + | Does |
|---|---|
| Left stick | D-pad |
| X | − |
| A | Home |
| B | Capture |
| Y | Recentre the screen |
| Right stick click | Quit to the game list |

## Performance

| Preset | Default on | Internal res | Upscale | Refresh |
|---|---|---|---|---|
| Potato | Quest 2 | 0.5x | FSR | 72 Hz |
| Low | Quest 3S / Pro | 0.75x | FSR | 72 Hz |
| Balanced | Quest 3 | 1x | Bilinear | 72 Hz |
| High | opt-in | 1x | Bilinear | 90 Hz |

Every preset uses async shaders, the disk shader cache, GPU ASTC decoding, low GPU accuracy, no AA and Boost GPU clock. The CPU is held at sustained-high because emulation is CPU-bound. The headset draws one flat layer and no 3D scene, so its GPU time goes almost entirely to the game.

A governor watches Lichii's per-frame CPU time. It drops a preset after 2 s of slowdown and climbs back after 12 s of headroom, never above your max. Upscaler and clock changes apply live. Internal resolution applies from the next game launch, which boots at whatever preset worked last time.

## How it fits into Lichii

| File | Role |
|---|---|
| `app/src/main/jni/quest/xr_app.cpp` | OpenXR host. It asks the Quest compositor for an Android Surface (`XR_KHR_android_surface_swapchain`) and hands it to Lichii in place of the SurfaceView, so Lichii's Vulkan renderer is unchanged. It also reads Touch, switches modes, drives haptics, and sets refresh rate and CPU/GPU levels. |
| `jni/quest/lichii_bridge.cpp` | Feeds Touch into Lichii's built-in virtual gamepad, which is always mapped to player 1. Also applies settings through `Settings::values.linkage`, handles pause, and reads perf stats. |
| `src/xr_common/{input_mode_manager,touch_mapper,perf_presets}.*` | Platform-independent logic shared with PC VR / Steam Frame, unit-tested in `src/xr_common/tests/`. |
| `java/.../quest/QuestBridge.kt` | Starts/stops the host, detects gamepads, routes the headset surface and the exit chord. |
| `EmulationActivity.kt`, `EmulationFragment.kt` | Small hooks, all no-ops unless `BuildConfig.IS_QUEST`. |
| `input_common/drivers/android.{h,cpp}` | Read-only tap on player 1's rumble so it reaches the Touch controllers. |
| `app/src/quest/AndroidManifest.xml` | Hybrid-app manifest: 2D game list, immersive game. |

## Check on first headset run

- **Logs:** `adb logcat -s LichiiQuest` should show `compositor surface ... handed to Lichii`, then `preset -> ...`.
- **Motion direction:** if a motion-control game turns the wrong way, flip `kGyroSign` / `kAccelSign` in `lichii_bridge.cpp`.
- **Return to game list:** if quitting doesn't reopen the game list panel, the Home hand-off in `QuestBridge.relaunchPanelInHome` needs adjusting for your Horizon OS version.
- **Store submission:** Meta's hybrid-app docs also ask for a Horizon OS SDK-version entry in the manifest. Add it from their current docs before submitting.

Desktop tests:

```
cd src/xr_common/tests
g++ -std=c++17 -I.. test_core.cpp ../{input_mode_manager,touch_mapper,perf_presets}.cpp \
  -o test_core && ./test_core
```
