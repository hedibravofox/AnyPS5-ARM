# Apple silicon (macOS) port

This fork started from the community macOS port in [mugurc/AnyPS5 `macos-port`](https://github.com/mugurc/AnyPS5/tree/macos-port). That port ran games as x86-64 programs under Rosetta 2, with Vulkan through MoltenVK. This fork uses neither: the engine and the game's translated code are native arm64, and the graphics driver runs on the in-tree Metal driver.

This page covers the oldest supported macOS and what the port changed in the engine. Elsewhere:

- Building the engine: [BUILD.md](BUILD.md)
- Making an app from a game: [native mode](../user/NATIVE.md)
- The design of the translator: [NATIVE_ARM64.md](NATIVE_ARM64.md)
- Tests that fail on macOS: [ctest-known-failures.txt](../../.github/anytogether-ci/ctest-known-failures.txt)

## Oldest macOS

The build is for macOS 15 and later, the launcher's oldest (`ANYPS5_MACOS_MINIMUM` in `CMakeLists.txt`): it sets `CMAKE_OSX_DEPLOYMENT_TARGET` to 15.0 unless one is given. The launcher, the converter and every game bundle name 15.0 as `LSMinimumSystemVersion`, so an older macOS refuses to open them and says which version is needed; `install.sh` says the same before it downloads anything. Without it the SDK's own version is the floor, and a toolkit built with the macOS 26 SDK imports what only macOS 26's libc++ has (`std::__from_chars_floating_point`), so dyld stops every game on macOS 14 and 15 with `Symbol not found ... (built for macOS 26.0 which is newer than running OS)`. An API newer than the target outside an availability check (`@available`, `__builtin_available`) is a build error (`-Werror=unguarded-availability-new`), and floating-point `std::from_chars` goes through `Aps5::FloatFromChars` (`core/libs/FloatChars.hpp`). `python3 tools/macos/minimum_macos.py <toolkit folder, file or .zip>` prints the `minos` of every Mach-O in it and fails above that minimum; `make_toolkit` (`tools/macos/toolkit_layout.sh`) runs it for the app and the download (`ANYPS5_ALLOW_NEWER_MACOS=1` only lists the files, for a toolkit kept to the Mac that built it).

## Changes to the engine

What the port changed on top of upstream:

- [GuestMemory.cpp](../../core/libs/prx/libSceAgcDriver/Execution/src/GuestMemory.cpp) and [DynamicLoader.cpp](../../core/libs/prx/libkernel/Module/src/DynamicLoader.cpp) compile on macOS. `main` had added Linux-only code to both after the port was based.
- When the device has no `robustness2.nullDescriptor`, the empty slots of the typed image heaps bind zeroed [placeholder images](../../core/libs/prx/libSceAgcDriver/Graphics/src/PlaceholderImages.cpp). Before this, every draw and dispatch failed on macOS.
- Shader stages without host subgroups (vertex and tessellation evaluation) run each invocation as a one-lane wave instead of failing validation.
- Guest thread destructors register through `_tlv_atexit`. libSystem's `__cxa_thread_atexit` returns void, and reading its result as an int freed a live registration twice.
- `dlsym`'s default scope finds the main program through dyld.
- Guest `mprotect` rounds to 16 KiB pages relative to the guest image's load bias. dyld only aligns a slide to 4 KiB, so rounding the absolute address protected the wrong pages (SIGBUS in Dreaming Sarah). Guest segments get maxprot rwx, and the image's no-access padding segments are registered.
- Without storage MSAA, multisampled image dimensions are emitted single-sample. This matches the single-sample images the driver creates; Dreaming Sarah's first shader clears an MSAA surface with `image_store`.
- Without `VK_EXT_depth_range_unrestricted`, a draw whose viewport depth leaves [0, 1] is drawn with [0, 1] when the depth cannot be observed (Unity's stencil clears in Kitaria Fables); see [TechnicalDebt](TechnicalDebt.md). Depth-tested draws with such a range still fail, with the range in the message.
- `sceKernelGetModuleInfoForUnwind` and `sceSysmoduleGetModuleInfoForUnwind` report the `eh_frame` tables of the relinked images, so a title's bundled `libc.prx` can catch C++ exceptions (Kitaria Fables' managed exceptions).
- macOS has a guest [write watch](../../core/libs/prx/libc/src/GuestWriteWatch.cpp). Without it the driver compared guest memory before every draw, a third of Dreaming Sarah's frame time; it write-protects watched pages and records the first write to each in a fault handler. See [TechnicalDebt](TechnicalDebt.md) for its costs and limits.
- Packaged titles start from Finder: `Contents/MacOS/app0` links to the game folder, where the executable loads its guest modules, and the soft open-file limit (256 for apps Finder opens) is raised when direct memory runs out of descriptors.
- Test fixes for macOS:
  - case-insensitive APFS in `guest_path_case`
  - the portability loader in `oversized_descriptor_sets`
  - the fixtures' temporary directory, about 720 MiB per run, is now cleaned up
  - `ProcessParametersFixture` gives a test executable process parameters through its own `__APS5DATA,__meta` section, laid out as the relinker writes it, so `dl_iterate_phdr` lists them as the main image's `PT_SCE_PROCPARAM`
- The AGC driver creates the GPU mutex before itself. Its destructor at exit locks that mutex, and macOS's `pthread_mutex_lock` fails on a destroyed one.
- libSceJson2 converts a number that `from_chars` reports out of range with `strtod_l` in the C locale. libc++'s stream extraction fails on every `ERANGE`, so an underflow to a denormal or zero was rejected as an overflow.
- When the AGC driver memory cannot be mapped at 0xF_E0000000, the libSceAgc static buffer functions throw.
- A positioned write on an `O_APPEND` regular file (`pwrite`, `pwritev`, AIO writes) appends and leaves the offset unchanged, as on FreeBSD; XNU's `pwrite` writes at the offset. See [libkernel debt](debt/libkernel.md).
- `sceKernelGetModuleList` and the module info calls also list the `.prx` libraries built from this repository, reporting their Mach-O segments, as Linux lists them through `dl_iterate_phdr`.
- `dlerror` keeps the whole message. dyld's errors list every path tried and were cut at 512 bytes, before the hint about the relinker's `--module-dir` option.

## Feasibility probes

[tools/macos/spikes](../../tools/macos/spikes) holds the probes that chose the first port's route (Rosetta and MoltenVK). They are kept as a record and are not needed to build or run anything.
