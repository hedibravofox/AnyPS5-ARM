# shader

## add Functional

- [Relaxed float f32 add and subtract NaNs](../../../core/shader/recompiler/Translation/src/TranslationContext/OperandAccess.cpp) (shader recompiler) - a shader compiled under relaxed float (a MoltenVK device with a window, any device with `APS5_RELAXED_FLOAT=1`, none with `APS5_EXACT_FLOAT=1`) returns the host's NaN from `v_add_f32`, `v_sub_f32` and `v_subrev_f32` instead of the sign and payload an AMD GPU selects from the operands, as it already does for multiplies. A guest that reads the bits of such a NaN gets a different NaN; results that are not NaN are unchanged. `APS5_RELAXED_F32_ADDS=0` selects again. Closes when: the selection costs little enough on Metal to stay on.
