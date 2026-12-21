# libSceAgcDriver

## add Functional

- [Mock command buffers in the Metal tests](../../../core/libs/prx/libSceAgcDriver/tests/MetalBufferDouble.hpp) (libSceAgcDriver) - CPU tests that record the engine's buffer copies, fills and updates on a mock command buffer reach their mock through test-only hooks (`TestHooks::copyBuffer`, `fillBuffer`, `updateBuffer`, found by symbol in test binaries), not Metal. Users: the files of the mock Vulkan device entry and [RecorderKeptBytes.cpp](../../../core/libs/prx/libSceAgcDriver/tests/RecorderKeptBytes.cpp). They move to a real Metal device before the Vulkan layer and the mock are removed.
