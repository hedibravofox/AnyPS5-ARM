# libSceAgcDriver

## add Functional

- [Per-draw GPU timing on Metal](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver) - `APS5_PROFILE_GPU_DRAWS` and `APS5_PROFILE_GPU_DRAW_STAGES` time each draw with timestamps written inside its render pass. Apple GPUs sample counters only at encoder stage boundaries, so the Metal backend throws on a timestamp inside a render pass, and `agc_driver_recorded_draw_stage_groups` skips there. Timing single draws would need each timed draw in a render pass of its own.
