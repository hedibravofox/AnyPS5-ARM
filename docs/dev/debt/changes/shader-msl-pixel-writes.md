# shader

## add Functional

- [Pixel programs that write memory in a multisampled pass](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - Apple's GPU runs such a program once per covered sample, the console once per pixel, so stores repeat and atomics and counters count too often. The SPIR-V version has the same fault, so these programs are written as MSL like the others; `agc_driver_pixel_sample_iteration` fails with both. Metal has no setting that turns this off. Closes when: only one invocation per pixel writes, and that test passes. Labels: code, macos
