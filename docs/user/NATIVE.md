**English** · [Türkçe](tr/NATIVE.md)

# Native mode: PS5 games on Apple silicon without Rosetta

PS5 games are x86-64 code; Apple silicon runs arm64. This fork translates a game's code to arm64 **once**, when the app is made, with its own [translator](../../tools/translator), and links it with system libraries built for arm64. Nothing runs under Rosetta. Graphics go through the in-tree [Metal driver](../../core/libs/prx/libSceAgcDriver/Execution/src).

The app's program is a `Mach-O 64-bit executable arm64`, and Activity Monitor shows it as **Apple** in the "Kind" column.

Which games have been tried, and how far they get: [compatibility list](COMPATIBILITY.md). The homebrew DOOM (`PPSA99666`) also ran natively in an earlier build: launcher at 60 FPS, attract demo and E1M1 at the game's 35 FPS.

## Requirements

- An Apple silicon Mac (M1 or later), macOS 15 or later
- Xcode command line tools: `xcode-select --install`
- `brew install cmake ninja llvm` (the translator links LLVM). Capstone comes from the `3rdparty/capstone` submodule.
- The game: a decrypted dump (fake-signed SELFs are fine)

## Build

From the repository root, with submodules checked out:

```sh
cmake -S . -B build-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build-arm64 all libs
cmake -S tools/translator -B build-translator -G Ninja -DCMAKE_BUILD_TYPE=Release -DLLVM_DIR=$(brew --prefix llvm)/lib/cmake/llvm
ninja -C build-translator
```

## Make an app for a game

`MyGame` is the dump, the folder with `eboot.bin` and `sce_sys`. It is only read. `work` is a new folder for the translated parts.

```sh
python3 tools/package_native_title.py prepare --dump MyGame --work work
python3 tools/package_native_title.py translate --work work --translator build-translator
python3 tools/package_native_title.py link --work work --libs build-arm64/core/libs/libs --translator build-translator
python3 tools/package_native_title.py bundle --work work --libs build-arm64/core/libs/libs --dump MyGame "My Game.app"
python3 tools/package_native_title.py check "My Game.app"
```

1. **`prepare`** finds `eboot.bin` and every module of the game, unwraps them and lists them in `work/title.json`.
2. **`translate`** translates them, four at a time unless `--jobs` says otherwise. A large game takes long and needs several GB in `work`. The step continues where it stopped.
3. **`link`** binds everything into one arm64 program. It reads the engine build that holds `--libs`, so keep that build folder; for libraries copied elsewhere, name the build with `--build`, or let `package_native_title.py host-abi` write the calling tables once and pass that file with `--host-abi`. Imports that no arm64 library provides are listed in `work/link/stubbed.txt`; each stops the game with its name if it is ever called.
4. **`bundle`** writes the `.app`. It links to the dump for the game's data; `--copy-game` copies the data into the app instead.
5. **`check`** reads the app back: every file is arm64 and signed, and every import has an export.

For a program without modules of its own, `tools/translator/package_native_app.py` does it in one step:

```sh
python3 tools/translator/package_native_app.py --eboot MyGame/eboot.bin --game MyGame \
    --libs build-arm64/core/libs/libs --translator build-translator "My Game.app"
```

## Run

Double-click the app, or start it from a terminal with `open "My Game.app"`. To set a switch, name it with `--env`:

```sh
open --env APS5_NATIVE_TRACE=1 "My Game.app"
```

The output goes to `~/Library/Logs/AnyPS5/<title id>.log`, the shader cache to `~/Library/Caches/org.anyps5.<title id>`.

### Useful switches

| Variable | Effect |
|---|---|
| `APS5_NATIVE_TRACE=1` | logs every host call into game code (thread entries, callbacks) |
| `APS5_PAD_SCRIPT=/path/to/script.txt` | presses pad buttons at given times, for scripted runs; one event per line, such as `6000 cross` for Cross after 6 seconds |
| `APS5_PRESENT_OCCLUDED=1` | keeps presenting when the window is covered |

All variables: [ENVIRONMENT.md](../dev/ENVIRONMENT.md).

## Tests

```sh
python3 tools/translator/tests/run_native_fixtures.py build-translator build-arm64/core/libs/libs
```

It translates small PS5 programs, runs them and compares their output: imports, arithmetic, vector and x87 instructions, switch jump tables, calls between the game and the libraries. Some compare with the same C file built for x86-64, which needs Rosetta on the Mac that runs the tests; playing a game never does.

## How it works, briefly

1. **Translation:** `aps5-translator` decodes the eboot's x86-64 code with Capstone, lifts each function to LLVM IR over the x86 register state, and LLVM optimizes it and emits arm64. Functions are found from the entry point, symbols, relocations, call targets, code addresses taken with `lea`, and switch jump tables.
2. **Memory:** guest memory is the host's, so loads and stores stay plain loads and stores at the same addresses.
3. **Calls into the libraries:** a game call to a system function goes straight to the arm64 library, with the arguments moved from x86 registers to arm64 ones. Variadic functions (`printf`, `sscanf`...) read the game's arguments the x86 way.
4. **Calls back into the game:** thread entries and callbacks are game addresses that the host calls directly. The game's image is not executable, so the call faults; the runtime catches the fault and runs the translated function instead.
5. **Per thread:** each thread gets its own x86 register state, stack and TLS block, laid out the way the PS5 expects.

Design details and the hard parts: [NATIVE_ARM64.md](../dev/NATIVE_ARM64.md).

## Known limits

- Few commercial games have been tried so far, and some run slowly: see the [compatibility list](COMPATIBILITY.md).
- An instruction or function that is not supported yet stops the game with a message that names it.
- New NaNs are positive on arm64 and negative on x86; code that looks at a NaN's sign can differ.
