# libSceAgcDriver

## add Functional

- [Metal tessellation patch index in instanced draws](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver, macOS) - Vulkan restarts `gl_PrimitiveID` at each instance; SPIRV-Cross's control kernel numbers patches across the whole dispatch. The Metal backend runs the control kernel once per instance for direct draws, so the control stage sees the restarting index. An indirect tessellated draw still runs one dispatch for all instances, and the evaluation stage's `gl_PrimitiveID` counts across instances in every draw; a shader that uses either as data in an instanced draw gets the wrong value. Closes when: indirect draws split by instance and the evaluation stage subtracts its instance's first patch.
