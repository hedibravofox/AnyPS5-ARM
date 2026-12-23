# libSceAgcDriver

## add Functional

- [Metadata fill hook at exit](../../../core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp) (libSceAgcDriver) - VulkanDevice installs a global metadata fill hook that captures the device and clears it in its destructor. Driver::stop holds the GPU mutex across the device's release, so no draw calls the hook then. A process that ends through static destruction without Driver::stop while a draw thread still records can call the hook as it is cleared or after the device's state is gone. The hook has no count of calls in flight that the destructor waits for, as the device-lost hook has.
