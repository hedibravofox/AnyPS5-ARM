# libSceAgcDriver

## add Functional

- [Metal tessellation patch outputs](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanGraphics.mm) (libSceAgcDriver, macOS) - SPIRV-Cross pads a control stage's per-point output record with every output location registered for the next stage, per-patch ones included, so the evaluation stage read later patches' control points at the wrong offset. The Metal backend therefore registers no per-patch outputs for the control stage: the patch record holds only what the control stage writes, at its own vector sizes. A pipeline whose evaluation stage reads a per-patch location the control stage does not write, or reads it wider, throws `MetalUnsupported` when the record sizes differ. Closes when: SPIRV-Cross checks the rate of registered outputs as it does for inputs.
