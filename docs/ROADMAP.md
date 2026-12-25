# Roadmap

The goal is to translate PS5 games to the Mac with the fewest layers between the game and the Mac. The five steps below are in order: when two of them compete, the earlier one comes first. How far each one is, counted from the source: [progress page](https://hedibravofox.github.io/AnyPS5-ARM-native/).

✅ done · 🔧 in progress · ⏭️ next

## The base: native arm64 🔧

A game's x86-64 code is translated once, when its app is made. Design: [NATIVE_ARM64.md](dev/NATIVE_ARM64.md).

| | Step |
|---|---|
| ✅ | The engine builds for arm64 only, and CI tests that build. |
| ✅ | The translator and the packaging steps are on main ([native mode](user/NATIVE.md)). |
| ✅ | Exceptions, context switches, V8's built-in routines and MMX. |
| 🔧 | The instructions and system functions that further games need. |
| 🔧 | The tests that fail only in the arm64 build, listed in [ctest-known-failures.txt](../.github/mac-ci/ctest-known-failures.txt). |

## 1. Remove SPIR-V ✅

| | Step |
|---|---|
| ✅ | The recompiler writes Metal's shading language itself, by default. |
| ✅ | No shader takes the route through SPIR-V any more, tessellation included. |
| ✅ | The driver reads what it needs, such as the list of resources, from the Metal version of a shader. |
| ✅ | The tests check Metal text. |
| ✅ | The SPIR-V writer and the libraries it needed are gone. An operation without a Metal version stops the program with an error that names it. |

Old names such as `SpirvTarget` are still in the source. They go with the Vulkan layer in step 2.

## 2. Direct Metal 🔧

| | Step |
|---|---|
| ✅ | Graphics run on an in-tree Vulkan subset written on Metal, without MoltenVK. |
| 🔧 | The window and the leftovers of MoltenVK. |
| ✅ | Vulkan's render passes, framebuffers and pipeline libraries. The driver begins each Metal pass from the images it draws to. |
| 🔧 | The rest of the pipelines, images and memory, command recording and presentation, one group at a time. |
| ⏭️ | The Vulkan layer, its headers and names go. |

## 3. The app on this engine 🔧

| | Step |
|---|---|
| ✅ | The launcher makes native apps when its engine folder contains the translator. |
| ✅ | A first game from install to play in the launcher, then a new start and its save again. |
| 🔧 | More games, and the app in daily use. |
| ⏭️ | The launcher's Rosetta route goes. |

## 4. Remove Linux and Windows code 🔧

| | Step |
|---|---|
| ✅ | The builds for other systems and the x86-64 macOS build. |
| 🔧 | The code only those builds used, in the engine, the tests and the tools. |

## 5. Performance ⏭️

| | Step |
|---|---|
| ⏭️ | Fewer pauses while shaders are compiled, and less work for the processor per draw. |

## Upstream

This fork is based on [boykopovar/AnyPS5](https://github.com/boykopovar/AnyPS5) and [AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM). Changes made here stay in this fork.
