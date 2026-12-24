# libSceAgcDriver

## add Functional

- [Metal tessellation patch index in instanced draws](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver, macOS) - Vulkan restarts `gl_PrimitiveID` at each instance; the Metal backend runs the control kernel once per instance, so the control stage sees the restarting index. The evaluation stage's patch index counts across instances; a shader that uses it as data in an instanced draw gets the wrong value. Closes when: the evaluation stage subtracts its instance's first patch.
