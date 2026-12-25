# shader

## add Functional

- [Sample LOD](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) comes from the host sampler. RDNA2 (gfx1036, AMD Windows driver 32.0.21045.16010, [hardware oracle](../HW_ORACLE.md)) and AMD's Windows driver return log2 of the gradient length within 1/256 at every angle. Apple GPUs are not measured, and an NVIDIA GPU varied with the direction by up to 0.08. A nearest-mip sample near a level boundary can therefore read another level. The PS5's gfx1013 is not measured.
