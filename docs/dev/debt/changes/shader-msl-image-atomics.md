# shader

## add Functional

- [8- and 16-bit image atomics in MSL](../../../core/shader/recompiler/MslBackend/src/MslImageAtomics.cpp) (shader, macOS) - the module lists the image modes it has no code for, and a pipeline that selects one keeps SPIR-V. This holds for 32-bit image atomics on 8- and 16-bit formats: Metal has no texture atomics there, SPIR-V takes a lock from the driver's table, and the only test of that lock, `agc_driver_image_atomics_narrow`, stays out of Metal runs as a possible GPU hang. Multisampled images and GCN image addresses keep the whole program on SPIR-V. Closes when: these modes are written as MSL and that test runs regularly on Metal. Labels: code, macos
