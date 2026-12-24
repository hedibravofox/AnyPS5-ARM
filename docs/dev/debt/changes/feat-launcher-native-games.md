# TechnicalDebt

## add Functional

- The Mac launcher applies no resolution patch and no relinker option to a native game: the translation reads the dump's own executables ([NativeTitle.swift](../../tools/macos/launcher/Sources/AnyPS5Core/NativeTitle.swift))
- Save Sync is off for native games in the Mac launcher. A native game has an online slot and a sync folder of its own, checked against a stand-in server only, so its progress would not reach an older copy of the same game
- The Mac launcher's Update from Git configures an x86-64 build and makes an engine without the translator, so it makes no engine from a checkout of this repository and is not offered while the app's own engine is native ([EngineCheckout.swift](../../tools/macos/launcher/Sources/AnyPS5Core/EngineCheckout.swift))
