# shader

## add Functional

- [8- and 16-bit image atomics in MSL](../../../core/shader/recompiler/MslBackend/src/MslImageAtomics.cpp) (shader, macOS) - Metal has no texture atomics for these formats, so MSL takes a lock per texel from the driver's table, like SPIR-V. `agc_driver_image_atomics_narrow`, in which 2048 threads wait for the locks, passed once on an Apple M5 Pro in a supervised run and stays out of regular Metal runs as a possible GPU hang. In pixel programs (`agc_driver_pixel_helper_image_atomics_narrow`) they have not run. Multisampled images and GCN image addresses keep the whole program on SPIR-V. Closes when: both tests run regularly on Metal and the two remaining cases are written as MSL. Labels: code, macos
