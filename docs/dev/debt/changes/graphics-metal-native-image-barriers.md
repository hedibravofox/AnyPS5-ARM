# libSceAgcDriver

## add Functional

- [Metal pipeline barriers ignore layouts and image ranges](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver) - On macOS every engine pipeline barrier with image barriers is one `Metal::PipelineBarrier`, a barrier over every buffer and texture of the encoder: layouts, image ranges, access masks and dependency flags are not used. Mock-device tests see it as `vkCmdPipelineBarrier` with dependency flags 0 through the test-only `TestHooks::pipelineBarrier`. The presentation path's swapchain barrier keeps the Vulkan call.
