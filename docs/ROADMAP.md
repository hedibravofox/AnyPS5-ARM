**English** · [Türkçe](tr/ROADMAP.md)

# Roadmap

The goal is to translate PS5 games to the Mac with the fewest layers between the game and the Mac. How far each part is, counted from the source: [progress page](https://hedibravofox.github.io/AnyPS5-ARM-native/). Which games have been tried: [compatibility list](user/COMPATIBILITY.md).

✅ done · 🔧 in progress · ⏭️ next

## 1. Game code: native arm64 🔧

A game's x86-64 code is translated once, when its app is made. Design: [NATIVE_ARM64.md](dev/NATIVE_ARM64.md).

| | Step |
|---|---|
| ✅ | The engine builds for arm64 only, and CI tests that build. |
| ✅ | The translator and the packaging steps are on main ([native mode](user/NATIVE.md)). |
| ✅ | What the first commercial games needed: exceptions, context switches, V8's built-in routines and MMX. |
| 🔧 | The instructions and system functions that further games need. |
| 🔧 | The tests that fail only in the arm64 build, listed in [ctest-known-failures.txt](../.github/anytogether-ci/ctest-known-failures.txt). |

## 2. Graphics: Metal directly 🔧

| | Step |
|---|---|
| ✅ | Graphics run on an in-tree Vulkan subset written on Metal. |
| 🔧 | The driver records its work straight into Metal, without the Vulkan calls in between. |

## 3. Shaders: straight to Metal's language 🔧

| | Step |
|---|---|
| ✅ | PS5 shaders become SPIR-V, then Metal's shading language. |
| ✅ | The recompiler writes Metal's shading language itself, by default. |
| 🔧 | The operations it cannot write yet still go through SPIR-V. |

## 4. Removing what is no longer used 🔧

| | Step |
|---|---|
| ✅ | MoltenVK and the x86-64 macOS build. |
| 🔧 | The code only those builds used, and the Linux code. |

## 5. The launcher on the native engine ⏭️

| | Step |
|---|---|
| ⏭️ | The launcher in this repository still makes x86-64 apps for Rosetta and cannot use this engine. It is being moved to the native engine. |

## Upstream

This fork is based on [boykopovar/AnyPS5](https://github.com/boykopovar/AnyPS5) and [AnyTogether/AnyPS5-ARM](https://github.com/AnyTogether/AnyPS5-ARM). Changes made here stay in this fork.
