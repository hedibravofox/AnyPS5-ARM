# libSceAgcDriver

## add Functional

- [Mock buffer binds and destroys in the Metal tests](../../../core/libs/prx/libSceAgcDriver/tests/MetalBufferDouble.hpp) (libSceAgcDriver) - CPU tests that run the engine on a mock Vulkan device reach their mock through test-only hooks (`TestHooks::bindBuffer`, `destroyBuffer`, `freeMemory`, found by symbol in test binaries) when the engine binds a buffer into memory or destroys one, not Metal; `BufferPool.cpp` skips its device function table case on macOS. Users: the files of the mock Vulkan device entry. They move to a real Metal device before the Vulkan layer and the mock are removed.
