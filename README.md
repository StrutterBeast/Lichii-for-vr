<!--
# SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

# SPDX-License-Identifier: GPL-2.0-or-later
-->

<h2 align="center">⚠️ Unofficial VR Fork — Not Affiliated with Upstream Lichii ⚠️</h2>

> [!IMPORTANT]
> **This is an independent VR fork.** The maintainer of this repository is **not associated or affiliated with the upstream Lichii project** (`zortos293/Lichii`), Eglantine, Eden, yuzu, Sudachi, or Nintendo. This repository only attributes upstream Lichii and provides an experimental VR port.
>
> For the official flat-screen Lichii builds, visit the upstream [releases page](https://github.com/zortos293/Lichii/releases) or the upstream [game compatibility website](https://lichii.zortos.me).

<p align="center">
  <img src="dist/branding/lichii_icon_with_logo.png" alt="Lichii VR Fork" width="600">
</p>

# Lichii VR (Unofficial Port)

This project is an experimental, open-source **VR port** based on **Lichii** (`zortos293/Lichii`), a Nintendo Switch and Switch 2 emulator written in C++. It preserves the upstream work of Lichii, Eglantine, Eden, yuzu, and Sudachi while adding VR/OpenXR support.

This is an independent fork, not an official release of Lichii or any of its upstream projects, and is not affiliated with Nintendo.

## Downloads and setup

Download releases of this VR port only from this repository's releases page. For standard non-VR Lichii builds, download directly from the upstream [zortos293/Lichii releases page](https://github.com/zortos293/Lichii/releases).

Use homebrew you have permission to run, or your own games and system files dumped from a console you own, where permitted by applicable law. Games, keys and firmware are not included. This project does not provide download sources for them. Owning a console or game does not by itself establish permission to bypass access controls or redistribute its files.

### Existing saves and settings

Like upstream Lichii, this fork uses the `lichii` profile directories by default: `%APPDATA%\lichii` on Windows, and the `lichii` directories under `$XDG_DATA_HOME`, `$XDG_CONFIG_HOME` and `$XDG_CACHE_HOME` on Linux and macOS (defaulting to `~/.local/share/lichii`, `~/.config/lichii` and `~/.cache/lichii`). An existing portable `user/` directory still takes priority.

Back up your existing save and configuration directories before testing VR builds alongside standard Lichii builds.

## Compatibility and issue reports

Compatibility and performance vary by game, VR headset/runtime, hardware, and driver. Rendering errors, stutters, and crashes remain possible.

**Please do not report VR-specific bugs to the upstream Lichii repository.** Open issues related to the VR port directly in this repository's issue tracker, and include:

- The exact VR fork build, game version, VR headset/runtime (e.g., SteamVR, OpenXR), CPU, GPU, and driver version.
- Relevant emulator and VR settings, plus steps to reproduce the problem.
- A screenshot and the log from the affected session, after checking it for personal information.

Do not upload game files, keys, firmware, or private account information. Bug bundles, GPU traces, shader dumps, pipeline caches, and crash dumps can also contain game data—do not attach them to public reports.

## Building and contributing

See the [build guide](docs/Build.md), [user documentation](docs/user/README.md) and [coding guidelines](docs/Coding.md). Inherited documentation and internal build target names still use upstream names (`lichii` / `lichii.exe`).

Keep changes focused and distinguish code-level checks from actual gameplay testing.

## Artwork

Upstream Lichii logo, icon, and library artwork in [dist/branding](dist/branding) were created by YOB (yobslab). Windows, Linux, and macOS icon resources are generated from that artwork by [Generate-LichiiIcons.ps1](tools/Generate-LichiiIcons.ps1).

## Credits and license

This VR port is built upon and attributes the upstream **[Lichii](https://github.com/zortos293/Lichii)** project by **zortos293**, as well as the upstream **Eglantine**, **Eden**, **yuzu**, and **Sudachi** projects and their contributors (including Eglantine's original developer Camille LaVey).

The maintainer of this repository claims no affiliation with upstream Lichii and is solely maintaining the VR port modifications. All upstream attribution and third-party GPL license obligations continue to apply. See [LICENSE.txt](LICENSE.txt) and the source files for applicable license terms.

