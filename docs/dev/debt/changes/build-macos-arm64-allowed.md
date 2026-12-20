# TechnicalDebt

## add Build

- The macOS arm64 configuration (`-DCMAKE_OSX_ARCHITECTURES=arm64`) builds no prx library: every one links libc, whose guest CPU state, jump buffers and floating-point helpers are x86-64 only. Its CI job builds and tests only the relinker, `nid_patcher` and the write watch tests. Closes when: `all` and `libs` build for arm64 and the job runs the whole test suite.
- The macOS arm64 configuration leaves out the `register_context` tests (x86-64 assembly) and `libc_floating_point_contraction` (compiles with `-mfma`). Closes when: both run on arm64.
