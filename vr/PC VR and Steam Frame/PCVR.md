# Lichii VR: PC VR and Steam Frame

This is the desktop half of the VR port. It runs Lichii's normal Qt app and adds an OpenXR
"virtual screen" in the headset. The control scheme and auto-switching are the same as on the
Quest:

- With a **gamepad** (or keyboard) you get a big cinema screen 3 m away.
- **Pick up the motion controllers** and the game moves closer and the controllers become the
  Switch pad.
- **Put the gamepad back in your hands** and it returns to the cinema screen.

The desktop window keeps showing the game the whole time. If you take the headset off you can
carry on playing on the monitor; the game is not paused for that.

No games, keys or firmware are included.

## Where it runs

| Setup | How | Default preset |
|---|---|---|
| PC VR: Index, Vive, Pimax, WMR, Bigscreen Beyond, and others | Windows or Linux build with `LICHII_XR=ON`, using SteamVR or another OpenXR runtime | Ultra |
| Quest through Link, Air Link or Steam Link | Same PC build; the game runs on the PC GPU | Ultra |
| Steam Frame streaming from a PC | Same PC build, streamed through SteamVR | Ultra |
| Steam Frame standalone | Native **ARM64 Linux** build of Lichii on SteamOS, with `LICHII_XR=ON` | Low |

For Steam Frame standalone, the native ARM64 build is the supported path. Steam Frame can also
run Android apps, so the Quest APK might sideload. That route is untested, and the Quest
build's `com.oculus` intents and Meta-only extensions will not apply there.

## Build

The PC VR port is delivered as a patch on top of the Lichii source tree. Apply it first: without it
`LICHII_XR` and `src/lichii/xr` do not exist.

```
cd <lichii source root>
git am /path/to/lichii-vr-all-in-one.patch      # or: git apply --index /path/to/lichii-vr-all-in-one.patch
```

`lichii-vr-all-in-one.patch` carries both the Quest port and this one, so use it on a tree that
has neither. If the Quest port is already applied, apply only `lichii-pcvr-steamframe.patch`.

You need the OpenXR loader development package:

| Platform | Install |
|---|---|
| Windows | `vcpkg install openxr-loader` |
| Arch / SteamOS dev environment | `pacman -S openxr` |
| Debian / Ubuntu | `apt install libopenxr-dev` |

Then add one flag to your normal desktop configure:

```
cmake -B build -DLICHII_XR=ON <your usual options>
cmake --build build
```

With `LICHII_XR` left off (the default), the build is identical to stock Lichii.

To build for Steam Frame standalone, build the same way on an ARM64 Linux system, or
cross-compile for aarch64. `__aarch64__` selects the Steam Frame preset automatically.

## Use

1. Start SteamVR, or your OpenXR runtime, with the headset on.
2. Use the **Vulkan** renderer. The headset frame grab is only wired into Vulkan.
3. Start a game. The status bar shows "VR headset found". If no headset is found, Lichii plays
   normally on the desktop.

## Controls

The left-hand mapping is the same as on the Quest:

| Switch | Touch | Index | Steam Frame / anything else |
|---|---|---|---|
| A / B | A / B | right A / B | Bind in SteamVR's controller binding screen; actions are named after Switch buttons |
| X / Y | X / Y | left A / B | ↑ |
| ZL / ZR | Triggers | Triggers | ↑ |
| L / R | Grips | Grips (squeeze) | ↑ |
| Sticks, L3 / R3 | Thumbsticks | Thumbsticks | ↑ |
| + (tap) / shift layer (hold) | Menu | Left trackpad press | ↑ |
| Gyro | Right controller | Right controller | ↑ |

Shift layer (hold Menu):

| Combo | Does |
|---|---|
| Menu + left stick | D-pad |
| Menu + X | − |
| Menu + A | Home |
| Menu + B | Capture |
| Menu + Y | Recenter the screen |
| Menu + R3 | Stop the game |

**Rumble:** the left Joy-Con side goes to the left hand and the right side to the right hand.

## Settings (environment variables, optional)

| Variable | Values | Effect |
|---|---|---|
| `LICHII_XR` | `0` | Never start VR |
| `LICHII_XR_PRESET` | `potato` / `low` / `balanced` / `high` / `ultra` | Highest preset the auto-tuner may use |
| `LICHII_XR_MODE` | `auto` / `flat` / `vr` | Lock the play mode |

The VR settings are applied only while a game runs. They are put back when it stops, so
nothing VR-specific is saved to your config.

## Presets

| Preset | Internal resolution | Upscale | Headset screen |
|---|---|---|---|
| Potato | 0.5x | FSR | 1280×720 |
| Low | 0.75x | FSR | 1280×720 |
| Balanced | 1x | — | 1920×1080 |
| High | 1x | — | 1920×1080 |
| Ultra (PC only) | 2x | — | 2560×1440 |

The auto-tuner steps down when the game can't hold its frame rate and back up when it has room.
Internal resolution changes take effect at the next game start; filter and upscaler changes
apply immediately.

## How it works

1. `video_core/renderer_vulkan` composites each frame a second time at the headset-screen size.
   It reads the frame back through a ring of three buffers and publishes each one only when the
   GPU has finished, so the game never waits on it (`video_core/xr_mirror.*`).
2. `lichii/xr/xr_desktop_app.*` creates its own small Vulkan device through
   `XR_KHR_vulkan_enable2` and copies the newest frame into an OpenXR swapchain. That swapchain
   is shown as one quad layer, so the runtime never shares Lichii's device or queue.
3. Motion-controller input goes into Lichii's built-in virtual gamepad on player 1, the same
   path the Quest build uses.
4. Gamepad detection treats SDL, Joy-Con and GameCube adapter devices as "connected". Any
   button press that doesn't come from the headset controllers counts as gamepad activity.
5. `src/xr_common/` holds the mode switching, mapping and presets. It is shared with the Quest
   build and unit-tested in `src/xr_common/tests/`.

## Known limits / first-run checks

- **Not built or run yet.** The new files compile against the OpenXR, Vulkan and Lichii headers,
  but the full app hasn't been built and nothing has been tested on a headset.
- **OpenGL renderer:** VR does not work with it. Switch to Vulkan.
- **Steam Input:** if Steam turns the VR controllers into a virtual gamepad for Lichii, that
  pad looks like a real one, so picking up the controllers switches to flat mode. Turn Steam
  Input off for Lichii if that happens.
- **Latency:** the readback adds about one frame of latency compared with the monitor. That is
  fine for a virtual screen, but it is not zero.
- **Motion direction:** if motion controls turn the wrong way, flip `kGyroSign` / `kAccelSign`
  in `lichii/xr/xr_host.cpp`.
- **Swapchain format:** only 8-bit sRGB formats are accepted. A runtime that offers neither
  RGBA8 sRGB nor BGRA8 sRGB will fall back to desktop play.
