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
        a1["PS5 game<br/>(x86-64)"] --> a2["Translated once to arm64<br/>at conversion"] --> a3["Apple CPU"]
    end
    subgraph tcmd["Graphics commands"]
        direction LR
        c1["PS5 graphics<br/>commands"] --> c2["AnyPS5 driver<br/>(Vulkan)"] --> c3["In-tree Vulkan<br/>subset on Metal"] --> c4["Metal"] --> c5["Apple GPU"]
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
        g1["PS5 game<br/>(x86-64)"] --> g2["Translated once to arm64<br/>at conversion"] --> g3["Apple CPU"]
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

**Game code.** The [translator](tools/translator) reads the game's decrypted executable and its bundled modules and translates their x86-64 code once, when the game is converted, into native arm64 code that is linked into one Mac program ([design](docs/dev/NATIVE_ARM64.md), [usage](docs/user/NATIVE.md)). Rosetta 2 is not used. The translator and the engine's arm64 build are on main; more of the work that games need is on the [`native-arm64`](https://github.com/hedibravofox/AnyPS5-ARM-native/tree/native-arm64) branch and in open pull requests.

**System libraries.** The PS5's system modules are reimplemented as ordinary shared libraries under [core/libs/prx](core/libs/prx), which the relinked program links against. A function that is not implemented yet stops the game with an error naming it; it never pretends to succeed. Known gaps are listed per library in [docs/dev/debt](docs/dev/debt) ([how they are kept](docs/dev/TechnicalDebt.md)).

**Graphics.** The game's GPU command buffers go to the AGC driver ([libSceAgcDriver](core/libs/prx/libSceAgcDriver)), which records them as Vulkan work. The [shader recompiler](core/shader/recompiler) turns the PS5's shaders into SPIR-V.
- **Metal.** The AGC driver's Vulkan calls go to an in-tree Vulkan subset written on Metal ([source](core/libs/prx/libSceAgcDriver/Execution/src)), with no Vulkan loader and no MoltenVK; it translates the SPIR-V shaders into Metal's shading language with SPIRV-Cross. It needs macOS 15 or later.
- **Planned:** a driver that speaks Metal directly instead of Vulkan, and a shader path from the recompiler straight to Metal's shading language.

## State today

What main builds and runs:
- The engine builds for native arm64 only ([how](docs/dev/BUILD.md)); the build refuses x86-64. The [relinker](core/relinker), which writes x86-64 programs, still builds on its own.
- Graphics go through the in-tree Metal driver; MoltenVK is no longer used.
- The build targets macOS 15 or later. On an older macOS the launcher and every game refuse to open and say that macOS 15 is needed.
- On every pull request that changes the engine, automatic checks build it for arm64 and run the tests the change reaches, natively, on the maintainer's Mac (self-hosted runners); the graphics tests run there too, on its Apple GPU. Every test runs once a day, and the tests that open windows run only then, on GitHub's hosted Mac runners. Tests known to fail are [listed](.github/anytogether-ci/ctest-known-failures.txt) and left out. Pull requests from other forks run on GitHub's hosted Mac runners. Nothing is built or tested on Linux any more.

In development:
- Native arm64 translation of whole games: the [translator](tools/translator) and the packaging steps below are on main, but the games tried so far also need changes from open pull requests.
- The direct Metal driver and shader path described above.

### Tested games

Run with the game's code translated to native arm64 and graphics on the Metal driver; shaders still go through SPIR-V. This is a local test with branches that are not all on main yet, so a build of main does not reproduce them today.

| Game | Title ID | State | As of |
|---|---|---|---|
| Hollow Knight: Voidheart Edition | PPSA34971 | Reaches gameplay and plays smoothly at about 120 FPS on an M5 Pro, as observed by this fork's owner while playing | 2026-12-22 |

The full list, and how to add a result: [docs/user/COMPATIBILITY.md](docs/user/COMPATIBILITY.md).

## Build from source on macOS

This fork has no releases of its own: the install scripts and downloads of AnyTogether's project fetch their builds, not this fork's.

Requirements:
- A Mac with Apple silicon, macOS 15 or later
- Xcode command-line tools: `xcode-select --install`
- CMake 3.24 or later, Ninja and LLVM, which the translator uses: `brew install cmake ninja llvm`
- A decrypted dump of a game you own

Build the system libraries and the translator, both for arm64:

```sh
git clone --recursive https://github.com/hedibravofox/AnyPS5-ARM-native.git
cd AnyPS5-ARM-native
cmake -S . -B build-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-arm64
cmake --build build-arm64 --target libs
cmake -S tools/translator -B build-translator -G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR="$(brew --prefix llvm)/lib/cmake/llvm"
cmake --build build-translator
```

This gives the libraries in `build-arm64/core/libs/libs/` and the translator in `build-translator/`. More options, tests and tools: [docs/dev/BUILD.md](docs/dev/BUILD.md).

Translate a game and package it as an app:

```sh
python3 tools/package_native_title.py prepare --dump MyGame --work work
python3 tools/package_native_title.py translate --work work --translator build-translator
python3 tools/package_native_title.py link --work work --libs build-arm64/core/libs/libs --translator build-translator
python3 tools/package_native_title.py bundle --work work --libs build-arm64/core/libs/libs --dump MyGame "My Game.app"
python3 tools/package_native_title.py check "My Game.app"
```

The dump is only read, and the app links to it unless `bundle` is given `--copy-game`. Translating a large game takes a long time; `translate` continues where it stopped. Each step is explained in [native mode](docs/user/NATIVE.md), and the controls and logs are in the [guide](docs/user/GUIDE.md).

## Contributing

Read [CONTRIBUTING.md](CONTRIBUTING.md), the [conventions](docs/dev/CONVENTIONS.md) and, for AI agents, [AGENTS.md](AGENTS.md). Changes reach main only through pull requests.

## Credits

- **[AnyPS5](https://github.com/boykopovar/AnyPS5) by boykopovar** is where the core comes from: the relinker, the reimplemented system libraries and the shader recompiler. Every engine feature here starts from that work.
- **[mugurc's community macOS port](https://github.com/mugurc/AnyPS5/tree/macos-port)** of AnyPS5 added the Mach-O output that the macOS port builds on.
- **[AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM)** is the macOS port this fork comes from. It also holds the launcher (AnyPS5.app), the phone app and AnyTogether's online play, whose sources are still in this tree but are not part of this fork's work; see that project for them and for its own credits.
- **[SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross)** (Apache-2.0) turns the shaders into Metal's shading language for the Metal driver; **[SDL](https://github.com/libsdl-org/SDL)** (zlib) reads the controllers.
- **[AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)** (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT) is the FSR 1 upscaler: its `ffx_a.h` and `ffx_fsr1.h` are in [3rdparty/FidelityFX-FSR](3rdparty/FidelityFX-FSR) unchanged, with AMD's licence.
- The other third-party code is in [3rdparty](3rdparty), one submodule each, with its own licence.

## Disclaimer

This project is intended for interoperability, research, preservation and compatibility purposes. It does not include, distribute or require copyrighted software, firmware, cryptographic keys or proprietary libraries. Users are responsible for obtaining and using any binaries with this project in accordance with applicable laws and their license terms.

AnyPS5 is an independent project and is not affiliated with, authorized or endorsed by Sony Interactive Entertainment. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc.

## License

GNU General Public License version 2 only.
