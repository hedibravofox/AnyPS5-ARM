# libSceAgcDriver

## add Functional

- [Metal image objects and memory still pass through Vulkan entry points](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkan.mm) (libSceAgcDriver) - On macOS the engine gets image creation, requirements, binding, destruction and device memory allocation, freeing, mapping and range flushes from `Metal::NativeDeviceFunction`, which calls the Metal layer's functions without the device proc. They still take Vulkan structures; Metal-shaped signatures follow when the Vulkan layer is removed. Mock-device tests reach their own procs through the test-only `TestHooks::deviceFunction`. Image views, samplers, the device function table's memory entries and presentation's own allocations keep the Vulkan lookup.
