<h1 align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/brand/logo-dark.svg">
    <img src="docs/brand/logo-light.svg" alt="AnyPS5 for Mac" width="480">
  </picture>
</h1>

<p align="center"><b>Translated, not emulated.</b></p>

<p align="center"><sub>An independent project with no connection to Sony or Apple.</sub></p>

**PS5 games as native Mac apps on Apple silicon.** The game's code is translated for the Mac's chip, and its shaders are translated for Metal. There is no emulator, no virtual machine and no Rosetta.

You need a Mac with Apple silicon, macOS 15 or later, and a decrypted dump of a game you own.

This is an independent fork of [AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM), made only for the Mac. Its goal is to put as few layers as possible between the game and the Mac.

## How it works

The engine has three parts of its own:

- **Calque** makes a native Mac (arm64) copy of the game's code.
- **Reflet** rebuilds the game's shaders as native Metal shaders.
- **Alliage** translates the PS5's graphics commands into native Metal.

```mermaid
flowchart LR
    code["Game code<br/>(x86-64)"] -->|Calque, once,<br/>when the app is made| arm["Native Mac code<br/>(arm64)"]
    shaders["Game shaders<br/>(PS5 GPU code)"] -->|Reflet, while<br/>the game runs| metal["Metal shaders"]
    libs["PS5 system libraries"] -->|written anew| mac["Mac libraries<br/>(arm64)"]
    arm --> app["Mac app"]
    metal --> app
    mac --> app
```

- **Calque, the game code:** the [translator](tools/translator) turns the whole game into arm64 code once ([design](docs/dev/NATIVE_ARM64.md)). After that, it is an ordinary Mac program.
- **Reflet, the shaders:** the [shader translator](core/shader/recompiler) reads the PS5's GPU code and writes Metal's own language. There is no other format in between. Finished shaders are kept, so they are not translated again at the next start.
- **System libraries:** the PS5's [modules](core/libs/prx) are written from scratch for the Mac.
- **Alliage, the graphics:** our own [driver](core/libs/prx/libSceAgcDriver) runs the game's GPU commands on Metal, without MoltenVK.

## Where we stand

The way from the PS5's shaders to Metal is now direct. Until December 2026, some shaders still took a detour through SPIR-V, the shader format of Vulkan. That route is gone, together with the code and the libraries it needed.

| | Step | State |
|---|---|---|
| 1 | **Remove SPIR-V** | ✅ Done: no shader takes that route any more. A few old names are still in the source |
| 2 | **Direct Metal** | 🔧 In progress: the driver still works in Vulkan's terms, on a small layer of our own over Metal. That layer is being taken out piece by piece |
| 3 | **The app on this engine** | 🔧 In progress: the launcher can make native apps; its old Rosetta route still has to go |
| 4 | **Remove Linux and Windows code** | 🔧 In progress: only the Mac version is built; some leftovers are still in the source |
| 5 | **Performance** | ⏭️ After the steps before it |

The steps are in order: when two of them compete, the earlier one comes first. What each one contains is in the [roadmap](docs/ROADMAP.md), and how far it is, counted from the source, is on the **[progress page](https://hedibravofox.github.io/AnyPS5-ARM-native/)**.

## What to expect

- **There is no download yet.** You build it from source.
- **Not every game works.** Some system functions and some rare shader operations are still missing. The program then stops with an error that names what is missing; it never pretends that something worked. Known gaps are [listed](docs/dev/debt).
- **Making an app takes time.** A large game can take about an hour to translate, once.
- **The first start is slower,** because the game's shaders are translated then.

## Try it

1. Install Xcode's command-line tools and the build tools:

   ```sh
   xcode-select --install
   brew install cmake ninja llvm
   ```

2. Get the source:

   ```sh
   git clone --recursive https://github.com/hedibravofox/AnyPS5-ARM-native.git
   ```

3. Follow **[native mode](docs/user/NATIVE.md)**. It builds the engine and turns your dump into a Mac app.

Controls, settings and logs are in the [guide](docs/user/GUIDE.md), build options and tests in [BUILD](docs/dev/BUILD.md).

## Contributing

Read [CONTRIBUTING](CONTRIBUTING.md), the [conventions](docs/dev/CONVENTIONS.md) and, for AI agents, [AGENTS](AGENTS.md).

## Thanks

This project stands on:
- **[AnyPS5](https://github.com/boykopovar/AnyPS5)** by boykopovar: the relinker, the system libraries and the shader recompiler all started there.
- **[mugurc's macOS port](https://github.com/mugurc/AnyPS5/tree/macos-port)** of AnyPS5, which added the Mac program format.
- **[AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM)**, the macOS port this fork comes from. The launcher, the phone app and online play are its work.
- **[FEX](https://github.com/FEX-Emu/FEX)** (MIT) for its excellent x86 instruction tests, which check our translator whenever it changes.
- **[SDL](https://github.com/libsdl-org/SDL)** (zlib) for controllers.
- **[AMD FidelityFX Super Resolution 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR)** (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT) for upscaling, with AMD's licence in [3rdparty/FidelityFX-FSR](3rdparty/FidelityFX-FSR).

All other third-party code is in [3rdparty](3rdparty), each with its own licence.

## Disclaimer

This project is intended for interoperability, research, preservation and compatibility purposes. It does not include, distribute or require copyrighted software, firmware, cryptographic keys or proprietary libraries. Users are responsible for obtaining and using any binaries with this project in accordance with applicable laws and their license terms.

AnyPS5 is an independent project and is not affiliated with, authorized or endorsed by Sony Interactive Entertainment. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc.

## License

GNU General Public License version 2 only.
