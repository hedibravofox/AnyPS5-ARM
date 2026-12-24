# AnyPS5-ARM-native

PS5 games as native Mac programs, on Apple silicon.

AnyPS5 is not an emulator. It translates a game's code to arm64 once, when the app is made, and links it with the PS5's system libraries, rewritten from scratch. The result is an ordinary Mac app: no Rosetta, no MoltenVK, no virtual machine.

This fork of [AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM) supports only macOS 15 or later on Apple silicon. Its goal is to put as few layers as possible between the game and the Mac.

## Where we stand

The base is in place:
- **Game code** is translated to arm64 once and runs as native Mac code.
- **System libraries** all build for arm64. Some functions are still missing.
- **Graphics** run on our own Metal driver, not on MoltenVK.
- **Shaders** go from the PS5's format straight to Metal's language by default.

## Where we are heading

Five steps, in this order. When two of them compete, the earlier one comes first.

| | Step | Today | Reached when |
|---|---|---|---|
| 1 | **Remove SPIR-V** | A shader that needs an operation the direct route cannot write yet still goes through SPIR-V | No shader goes through SPIR-V, and its code and libraries are gone |
| 2 | **Direct Metal** | Our driver still works in Vulkan's terms, on a small Vulkan layer we wrote over Metal | The driver calls Metal itself, and no Vulkan is left |
| 3 | **The app on this engine** | The launcher can make native apps; a first game has gone from install to play and back into its save | Games go from install to play in the launcher, and its Rosetta route is gone |
| 4 | **Remove Linux and Windows code** | The engine builds only for the Mac; leftovers for other systems are still in the source | Only code the Mac uses is left |
| 5 | **Performance** | Waits for the steps before it | No fixed end: it builds on the simpler engine that steps 1 to 4 leave |

Steps 1 to 4 have begun. SPIR-V will go before every rare operation has a Metal version; a shader that needs a missing one then stops the program with an error that names it.

How far each step is, counted from the source: **[progress page](https://hedibravofox.github.io/AnyPS5-ARM-native/)**. What each step contains: [roadmap](docs/ROADMAP.md).

## Try it

There are no ready-made downloads; you build it from source. You need:
- a Mac with Apple silicon and macOS 15 or later
- Xcode's command-line tools: `xcode-select --install`
- the build tools: `brew install cmake ninja llvm`
- a decrypted dump of a game you own

```sh
git clone --recursive https://github.com/hedibravofox/AnyPS5-ARM-native.git
```

Then follow **[native mode](docs/user/NATIVE.md)**, which builds the engine and turns a dump into an app. Controls and logs are in the [guide](docs/user/GUIDE.md), build options and tests in [BUILD](docs/dev/BUILD.md).

## How it works

- **[Translator](tools/translator):** turns the game's x86-64 code into arm64 ([design](docs/dev/NATIVE_ARM64.md)).
- **[System libraries](core/libs/prx):** the PS5's modules, reimplemented. A missing function stops the game and names itself; it never pretends to succeed. Known gaps are [listed](docs/dev/debt).
- **[Graphics driver](core/libs/prx/libSceAgcDriver):** runs the game's GPU commands on Metal.
- **[Shader recompiler](core/shader/recompiler):** translates the game's shaders for the Mac's GPU.

## Contributing

Read [CONTRIBUTING](CONTRIBUTING.md), the [conventions](docs/dev/CONVENTIONS.md) and, for AI agents, [AGENTS](AGENTS.md).

## Thanks

This project stands on:
- **[AnyPS5](https://github.com/boykopovar/AnyPS5)** by boykopovar: the relinker, the system libraries and the shader recompiler all started there.
- **[mugurc's macOS port](https://github.com/mugurc/AnyPS5/tree/macos-port)** of AnyPS5, which added the Mac program format.
- **[AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM)**, the macOS port this fork comes from. The launcher, the phone app and online play are its work.
- **[FEX](https://github.com/FEX-Emu/FEX)** (MIT) for its excellent x86 instruction tests, which check our translator whenever it changes.
- **[SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross)** (Apache-2.0) for shaders and **[SDL](https://github.com/libsdl-org/SDL)** (zlib) for controllers.
- **[AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)** (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT) for upscaling, with AMD's licence in [3rdparty/FidelityFX-FSR](3rdparty/FidelityFX-FSR).

All other third-party code is in [3rdparty](3rdparty), each with its own licence.

## Disclaimer

This project is intended for interoperability, research, preservation and compatibility purposes. It does not include, distribute or require copyrighted software, firmware, cryptographic keys or proprietary libraries. Users are responsible for obtaining and using any binaries with this project in accordance with applicable laws and their license terms.

AnyPS5 is an independent project and is not affiliated with, authorized or endorsed by Sony Interactive Entertainment. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc.

## License

GNU General Public License version 2 only.
