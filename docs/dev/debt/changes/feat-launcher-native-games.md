# TechnicalDebt

## add Functional

- The Mac launcher applies no resolution patch and no relinker option to a native game: the translation reads the dump's own executables ([NativeTitle.swift](../../tools/macos/launcher/Sources/AnyPS5Core/NativeTitle.swift))
- Save Sync is off for native games in the Mac launcher, because how a native and an older copy of one game share the online saves has not been tested
- The Mac launcher's Update from Git configures an x86-64 build and makes an engine without the translator, so it makes no engine from a checkout of this repository ([EngineCheckout.swift](../../tools/macos/launcher/Sources/AnyPS5Core/EngineCheckout.swift))
