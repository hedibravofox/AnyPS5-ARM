# TechnicalDebt

## add Build

- The full macOS build is arm64 only, but two tools still convert titles for the x86-64 engine under Rosetta: the launcher ([EngineCheckout.swift](../../tools/macos/launcher/Sources/AnyPS5Core/EngineCheckout.swift) configures a checkout for x86_64, which the build now refuses, and its installer relinks with `--to-rosetta`) and [title_run.py](../../tools/title_run.py), which relinks with `--macos --to-rosetta` on macOS. Neither can use an engine built from this fork; the launcher still works with downloaded x86-64 engines. Closes when: both package titles with the translator, or are removed.
- The code that only the x86-64 macOS build used is still in the tree: the `NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64"` blocks in the CMake files and the `__x86_64__` branches under `core/libs`. Closes when: it is removed.
