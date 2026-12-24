# libSceAgcDriver

## add Functional

- [Saved MSL translations](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanPipelines.mm) (libSceAgcDriver, macOS) - builds that translated SPIR-V to MSL saved the result under `msl/<version>` in the shader cache directory. Nothing reads or deletes these folders any more; they can be deleted by hand.
