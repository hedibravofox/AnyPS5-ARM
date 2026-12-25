# shader

## add Functional

- [image_get_lod](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) returns the LOD the host calculates. RDNA2 (gfx1036, AMD Windows driver 32.0.21045.16010, [hardware oracle](../HW_ORACLE.md)) and AMD's Windows driver return log2 of the footprint with its fraction rounded to 1/256, so a 1.125-texel step gives 44/256 and a 3-texel step 1.5859 in both components with a linear mip filter. How Apple GPUs round the fraction is not measured. The PS5's gfx1013 is not measured.
