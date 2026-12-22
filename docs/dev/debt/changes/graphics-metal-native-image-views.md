# libSceAgcDriver

## add Functional

- [Metal image views and samplers still take Vulkan create infos](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkan.mm) (libSceAgcDriver) - On macOS the engine creates and destroys image views and samplers through `Metal::NativeDeviceFunction`, which calls the Metal layer's functions without the device proc, but they still take `VkImageViewCreateInfo` and `VkSamplerCreateInfo`; Metal-shaped calls follow when the Vulkan layer is removed. Mock-device tests reach their own procs through the test-only `TestHooks::deviceFunction`.
