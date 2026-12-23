# AnyPS5-ARM-native

PS5 games as native Mac programs, on Apple silicon.

AnyPS5 is not an emulator. It translates a game's code to arm64 once, when the app is made, and links it with the PS5's system libraries, rewritten from scratch. The result is an ordinary Mac app: no Rosetta, no MoltenVK, no virtual machine.

This fork of [AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM) supports only macOS 15 or later on Apple silicon. Its goal is to put as few layers as possible between the game and the Mac.

## Where we stand

| Part | Today | Goal |
|---|---|---|
| **Game code** | Translated once to arm64 | Reached; more instructions and functions are added as games need them |
| **System libraries** | All built for arm64; some functions are still missing | Every function games use |
| **Graphics** | A driver written for Vulkan, running on our own Vulkan layer over Metal | Metal directly |
| **Shaders** | PS5 → SPIR-V → Metal | PS5 → Metal |

The figures, counted from the source: **[progress page](https://hedibravofox.github.io/AnyPS5-ARM-native/)**.

### What we are working on

- **Shaders:** making the direct route to Metal's shading language the default, then removing SPIR-V.
- **Graphics:** replacing the driver's Vulkan calls with Metal, one group at a time.
- **Speed:** fewer pauses while shaders are compiled, and cheaper draws in scenes with thousands of them.

### Tested games

| Game | Title ID | Mac |
|---|---|---|
| Hollow Knight: Voidheart Edition | PPSA34971 | MacBook Pro (M5 Pro) |
| Minecraft | PPSA17221 | MacBook Pro (M5 Pro) |
| Grand Theft Auto V | PPSA04263 | MacBook Pro (M5 Pro) |

Details, and how to add a result: [compatibility list](docs/user/COMPATIBILITY.md).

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

Read [CONTRIBUTING](CONTRIBUTING.md), the [conventions](docs/dev/CONVENTIONS.md) and, for AI agents, [AGENTS](AGENTS.md). What comes next is in the [roadmap](docs/ROADMAP.md).

## Thanks

**[FEX](https://github.com/FEX-Emu/FEX)** deserves a special mention. FEX runs x86 programs on arm64 Linux, and its team has written an excellent, very thorough set of x86 instruction tests. We run about 1,400 of them against our translator whenever it changes. They exposed real mistakes in it, in bit scans and rounding modes among others, and they are a large part of why we can trust the translated code. The tests are used under FEX's MIT licence.

This project also stands on:
- **[AnyPS5](https://github.com/boykopovar/AnyPS5)** by boykopovar: the relinker, the system libraries and the shader recompiler all started there.
- **[mugurc's macOS port](https://github.com/mugurc/AnyPS5/tree/macos-port)** of AnyPS5, which added the Mac program format.
- **[AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM)**, the macOS port this fork comes from. The launcher, the phone app and online play are its work.
- **[SPIRV-Cross](https://github.com/KhronosGroup/SPIRV-Cross)** (Apache-2.0) for shaders and **[SDL](https://github.com/libsdl-org/SDL)** (zlib) for controllers.
- **[AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)** (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT) for upscaling, with AMD's licence in [3rdparty/FidelityFX-FSR](3rdparty/FidelityFX-FSR).

All other third-party code is in [3rdparty](3rdparty), each with its own licence.

## Disclaimer

This project is intended for interoperability, research, preservation and compatibility purposes. It does not include, distribute or require copyrighted software, firmware, cryptographic keys or proprietary libraries. Users are responsible for obtaining and using any binaries with this project in accordance with applicable laws and their license terms.

AnyPS5 is an independent project and is not affiliated with, authorized or endorsed by Sony Interactive Entertainment. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc.

## License

GNU General Public License version 2 only.
