# shader

## add Functional

- [Relaxed float NaNs](../../../core/shader/recompiler/Translation/src/FloatInstructions.cpp) (shader recompiler) - on a MoltenVK device with a window (any device with `APS5_RELAXED_FLOAT=1`, none with `APS5_EXACT_FLOAT=1`), f32 arithmetic, native f16 arithmetic (packed and scalar adds, multiplies and FMAs) and f16 widening and narrowing conversions return the host's NaN instead of the NaN payload an AMD GPU selects from the operands. Reproducing the payloads more than doubled the SPIR-V of large shaders. A guest that reads the bits of a NaN result gets a different NaN. Closes when: the payload selection costs little enough on MoltenVK to stay on.
