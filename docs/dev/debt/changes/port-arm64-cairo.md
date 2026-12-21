# libcairo

## add Functional

- On arm64 [libcairo](../../../core/libs/prx/libcairo/CMakeLists.txt) (libcairo) links a [pixman](../../../cmake/Pixman.cmake) that uses its C paths only: its SSE2 and SSSE3 paths are x86-64 code, and its AArch64 NEON assembly, written for GNU as, is not built for Apple's assembler. Results are pixman's, which its own tests hold equal across paths, and cairo's tests pass; compositing runs slower than with SIMD. Closes when: pixman's AArch64 NEON paths build for macOS.
