**English** · [Türkçe](tr/ROADMAP.md)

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
| 🔧 | The tests that fail only in the arm64 build, listed in [ctest-known-failures.txt](../.github/anytogether-ci/ctest-known-failures.txt). |

## 1. Remove SPIR-V 🔧

| | Step |
|---|---|
| ✅ | The recompiler writes Metal's shading language itself, by default. |
| 🔧 | The operations that programs and tests use and that still go through SPIR-V, tessellation among them. |
| 🔧 | What the driver still reads from the SPIR-V version of a shader, such as its list of resources. |
| 🔧 | The tests that check SPIR-V text check Metal text instead. |
| ⏭️ | SPIR-V, its writer and its libraries go. An operation still missing then stops the program with an error that names it. |

## 2. Direct Metal 🔧

| | Step |
|---|---|
| ✅ | Graphics run on an in-tree Vulkan subset written on Metal, without MoltenVK. |
| 🔧 | The window and the leftovers of MoltenVK. |
| ⏭️ | Render passes, pipelines, images and memory, command recording and presentation, one group at a time. |
| ⏭️ | The Vulkan layer, its headers and names go. |

## 3. The app on this engine 🔧

| | Step |
|---|---|
| ✅ | The launcher makes native apps when its engine folder contains the translator. |
| 🔧 | A game from install to play in the launcher. So far only small test programs have gone through it. |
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
