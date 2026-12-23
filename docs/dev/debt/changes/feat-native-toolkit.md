# TechnicalDebt

## add Functional

- The [engine toolkit](../../tools/macos/toolkit_layout.sh) carries the LLVM the translator was built with. Homebrew builds LLVM, zstd and z3 for the macOS of the Mac it runs on, so a toolkit made with it needs that macOS or a later one, and `minimum_macos.py` stops it unless `ANYPS5_ALLOW_NEWER_MACOS=1` is set. A toolkit for macOS 15 needs an LLVM built for macOS 15
