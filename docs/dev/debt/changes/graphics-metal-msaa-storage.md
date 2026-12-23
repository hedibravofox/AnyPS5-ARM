# libSceAgcDriver

## add Functional

- [Multisampled color target storage without multisampled storage images](../../../core/libs/prx/libSceAgcDriver/Graphics/src/MultisampleTarget.cpp) (libSceAgcDriver) - on a device without `shaderStorageImageMultisample` (Metal), EQAA targets, arrays, volumes, mips, sample counts other than 2, 4 and 8, formats the sample readback does not know, targets too wide for the device and storage atomics still throw. Other targets bind a single-sample image as wide as the target times its sample count (sample s of pixel x at column x times the count plus s), which the recompiler addresses with the count from the descriptor's last level; a store to a sample past the count is dropped. Every recorded use copies all samples into that image before its work and back after it by a sample-rate-shading draw, whether or not the shader stored: two full sample copies per use.
