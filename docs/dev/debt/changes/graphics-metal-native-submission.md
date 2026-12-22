# libSceAgcDriver

## add Functional

- [Metal command buffers, submission and fences still take Vulkan structures](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkan.mm) (libSceAgcDriver) - On macOS the recorder and the engine's one-off submissions get command pools and buffers, begin and end, queue submission and waits, fences, semaphores and timestamp queries from `Metal::NativeDeviceFunction`, which calls the Metal layer without the device proc. They still take `VkSubmitInfo`, `VkFence` and the other Vulkan structures; Metal command buffers and `MTLSharedEvent`-shaped calls follow when the Vulkan layer is removed. Presentation in `VulkanDevice.cpp` and the command checkpoints keep the Vulkan calls. Mock-device tests reach their own procs through the test-only `TestHooks::deviceFunction`, `commandFunction` and `queueFunction`.
