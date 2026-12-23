# libSceAgcDriver

## add Functional

- [Metal barriers ignore stages and buffer ranges](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver) - On macOS a memory or buffer-only pipeline barrier is one `Metal::MemoryBarrier` over every buffer and texture of the encoder: the stages, access masks and buffer ranges it gets are not yet used to narrow it. Mock-device tests see these barriers as one `vkCmdPipelineBarrier` with a single memory barrier through the test-only `TestHooks::memoryBarrier`; buffer addresses go through `TestHooks::bufferAddress`.
