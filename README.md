# AnyPS5-ARM-native

AnyPS5 turns PS5 games into Mac programs: it relinks the game's executable into a macOS program and runs it against system libraries that are reimplemented from scratch. It is not an emulator. This repository is a fork of [AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM) and supports only macOS on Apple silicon.

## Goal

Translate PS5 games to the Mac as directly as possible, with the fewest layers between the game and the Mac. Where that means rewriting large parts of the engine, they are rewritten.

Progress toward the direct engine, counted from the source on every change: [this fork's progress page](https://hedibravofox.github.io/AnyPS5-ARM-native/).

How a game runs on a Mac, and the layers between the game and the Mac. The goal is to remove the boxes that exist only to translate between other translators.

Today (main):

```mermaid
flowchart TB
    subgraph tcode["Game code"]
        direction LR
        a1["PS5 game<br/>(x86-64)"] --> a2["Relinked Mac<br/>program (x86-64)"] --> a3["Rosetta 2"] --> a4["Apple CPU"]
    end
    subgraph tcmd["Graphics commands"]
        direction LR
        c1["PS5 graphics<br/>commands"] --> c2["AnyPS5 driver<br/>(Vulkan)"] --> c3["MoltenVK"] --> c4["Metal"] --> c5["Apple GPU"]
    end
    subgraph tsh["Shaders"]
        direction LR
        s1["PS5 shader"] --> s2["Engine's own<br/>form"] --> s3["SPIR-V<br/>(Vulkan's format)"] --> s4["Metal shading<br/>language"] --> s5["Apple's shader<br/>compiler"] --> s6["Apple GPU"]
    end
    tcode ~~~ tcmd ~~~ tsh
```

Goal of this fork:

```mermaid
flowchart TB
    subgraph gcode["Game code"]
        direction LR
        g1["PS5 game<br/>(x86-64)"] --> g2["Translated once to arm64<br/>at conversion (in development)"] --> g3["Apple CPU"]
    end
    subgraph gcmd["Graphics commands"]
        direction LR
        h1["PS5 graphics<br/>commands"] --> h2["AnyPS5 driver,<br/>Metal directly (planned)"] --> h3["Metal"] --> h4["Apple GPU"]
    end
    subgraph gsh["Shaders"]
        direction LR
        k1["PS5 shader"] --> k2["Engine's own<br/>form"] --> k3["Metal shading language<br/>(planned)"] --> k5["Apple's shader<br/>compiler"] --> k4["Apple GPU"]
    end
    gcode ~~~ gcmd ~~~ gsh
```

## How it works: PS5, engine, macOS

**Game code.** The [relinker](core/relinker) reads the game's decrypted ELF executable and its bundled modules and writes a Mach-O program for macOS ([usage](docs/user/USAGE.md)). The game's code stays x86-64, so on main it runs under Rosetta 2. Translating it once, when the game is converted, into native arm64 code is in development: the translator is on this fork's [`native-arm64`](https://github.com/hedibravofox/AnyPS5-ARM-native/tree/native-arm64) branch ([design](https://github.com/hedibravofox/AnyPS5-ARM-native/blob/native-arm64/docs/dev/NATIVE_ARM64.md)), and the engine's arm64 build is coming to main through pull requests. None of it is on main yet.

**System libraries.** The PS5's system modules are reimplemented as ordinary shared libraries under [core/libs/prx](core/libs/prx), which the relinked program links against. A function that is not implemented yet stops the game with an error naming it; it never pretends to succeed. Known gaps are listed per library in [docs/dev/debt](docs/dev/debt) ([how they are kept](docs/dev/TechnicalDebt.md)).

**Graphics.** The game's GPU command buffers go to the AGC driver ([libSceAgcDriver](core/libs/prx/libSceAgcDriver)), which records them as Vulkan work. The [shader recompiler](core/shader/recompiler) turns the PS5's shaders into SPIR-V.
- **Default: MoltenVK.** The Vulkan work runs through the Vulkan loader and MoltenVK, which turns it, and the SPIR-V shaders, into Metal.
- **Opt-in: this fork's Metal driver (experimental).** With `ANYPS5_GPU_BACKEND=metal`, the AGC driver's Vulkan calls go to an in-tree Vulkan subset written on Metal ([source](core/libs/prx/libSceAgcDriver/Execution/src)), with no Vulkan loader and no MoltenVK; it translates the SPIR-V shaders into Metal's shading language with SPIRV-Cross. It needs macOS 15 or later.
- **Planned:** a driver that speaks Metal directly instead of Vulkan, and a shader path from the recompiler straight to Metal's shading language. When the Metal driver becomes the default, MoltenVK is removed and this fork requires macOS 15.

## State today

What main builds and runs:
- The engine is x86-64 and runs under Rosetta 2. The full build refuses any other architecture on macOS.
- Graphics go through MoltenVK unless `ANYPS5_GPU_BACKEND=metal` is set.
- The build targets macOS 14 or later; the Metal driver needs macOS 15.
- On every pull request that changes the engine, automatic checks build it and run its tests on GitHub's Mac runners under Rosetta. Nothing is built or tested on Linux any more, and the graphics tests have no automatic checks until they run on the runner's Metal device.

In development, not on main:
- Native arm64 translation of the game's code (`native-arm64` branch and open pull requests).
- The Metal driver as the default, and the direct Metal driver and shader path described above.

Tested titles on this fork: GTA V (PPSA04263) runs its opening on the Metal driver with the game's code translated to native arm64, in local testing on an Apple silicon Mac with branches that are not yet on main. It is not playable from a build of main today. The game pages in [docs/games](docs/games) and the list in [docs/user/COMPATIBILITY.md](docs/user/COMPATIBILITY.md) come from AnyTogether's builds and have not been repeated on this fork.

## Build from source on macOS

This fork has no releases of its own: the install scripts and downloads of AnyTogether's project fetch their builds, not this fork's.

Requirements:
- A Mac with Apple silicon, macOS 14 or later (macOS 15 or later for the Metal driver)
- Rosetta 2: `softwareupdate --install-rosetta --agree-to-license`
- Xcode command-line tools: `xcode-select --install`
- CMake 3.24 or later and Ninja: `brew install cmake ninja`
- To package a game with MoltenVK: the [Vulkan SDK for macOS](https://vulkan.lunarg.com/sdk/home#mac), which provides the Vulkan loader and MoltenVK
- A decrypted dump of a game you own, with a plain ELF executable (a signed SELF does not work)

Build the relinker and the system libraries (on macOS the build is x86-64 by default):

```sh
git clone --recursive https://github.com/hedibravofox/AnyPS5-ARM-native.git
cd AnyPS5-ARM
cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-mac
cmake --build build-mac --target libs
```

This gives the relinker at `build-mac/core/relinker/relinker` and the libraries in `build-mac/core/libs/libs/`. More options, tests and tools: [docs/dev/BUILD.md](docs/dev/BUILD.md).

Convert a game and package it as an app:

```sh
build-mac/core/relinker/relinker --macos --to-rosetta MyGame/eboot.bin out/eboot
python3 tools/package_macos_app.py --relinked out --game MyGame \
    --libs build-mac/core/libs/libs --vulkan ~/VulkanSDK/<version>/macOS "My Game.app"
```

`--to-rosetta` rewrites the instructions Rosetta lacks. The steps, the dump's layout, the controls and the logs are in the [guide](docs/user/GUIDE.md#building-from-source); [docs/dev/MACOS_PORT.md](docs/dev/MACOS_PORT.md) lists what the macOS port changes.

## Contributing

Read [CONTRIBUTING.md](CONTRIBUTING.md), the [conventions](docs/dev/CONVENTIONS.md) and, for AI agents, [AGENTS.md](AGENTS.md). Changes reach main only through pull requests.

## Credits

- **[AnyPS5](https://github.com/boykopovar/AnyPS5) by boykopovar** is where the core comes from: the relinker, the reimplemented system libraries and the shader recompiler. Every engine feature here starts from that work.
- **[mugurc's community macOS port](https://github.com/mugurc/AnyPS5/tree/macos-port)** of AnyPS5 added the Mach-O output that the macOS port builds on.
- **[AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM)** is the macOS port this fork comes from. It also holds the launcher (AnyPS5.app), the phone app and AnyTogether's online play, whose sources are still in this tree but are not part of this fork's work; see that project for them and for its own credits.
- **[MoltenVK](https://github.com/KhronosGroup/MoltenVK)** (Khronos, Apache-2.0) runs the driver's Vulkan on Metal by default; **[SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross)** (Apache-2.0) turns the shaders into Metal's shading language for the Metal driver; **[SDL](https://github.com/libsdl-org/SDL)** (zlib) reads the controllers.
- **[AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)** (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT) is the FSR 1 upscaler: its `ffx_a.h` and `ffx_fsr1.h` are in [3rdparty/FidelityFX-FSR](3rdparty/FidelityFX-FSR) unchanged, with AMD's licence.
- The other third-party code is in [3rdparty](3rdparty), one submodule each, with its own licence.

## Disclaimer

This project is intended for interoperability, research, preservation and compatibility purposes. It does not include, distribute or require copyrighted software, firmware, cryptographic keys or proprietary libraries. Users are responsible for obtaining and using any binaries with this project in accordance with applicable laws and their license terms.

AnyPS5 is an independent project and is not affiliated with, authorized or endorsed by Sony Interactive Entertainment. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc.

## License

GNU General Public License version 2 only.
