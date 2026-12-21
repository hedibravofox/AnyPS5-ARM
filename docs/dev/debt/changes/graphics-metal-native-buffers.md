# libSceAgcDriver

## add Functional

- [Mock Vulkan device in the Metal tests](../../../core/libs/prx/libSceAgcDriver/tests/MetalBufferDouble.hpp) (libSceAgcDriver) - CPU tests that run the engine on a mock Vulkan device are not tests of Metal: on macOS they reach their mock through a test-only hook (`TestHooks::makeBuffer`, found by symbol in test binaries) for buffer creation, and `BufferPool.cpp` skips headroom under a buffer's memory type mask there. Users: [Graphics.cpp](../../../core/libs/prx/libSceAgcDriver/tests/Graphics.cpp) with [BdaResources.cpp](../../../core/libs/prx/libSceAgcDriver/tests/BdaResources.cpp), [DepthSurfaceReuse.cpp](../../../core/libs/prx/libSceAgcDriver/tests/DepthSurfaceReuse.cpp), [BufferPool.cpp](../../../core/libs/prx/libSceAgcDriver/tests/BufferPool.cpp), [HostImportRetireHold.cpp](../../../core/libs/prx/libSceAgcDriver/tests/HostImportRetireHold.cpp). They move to a real Metal device before the Vulkan layer and the mock are removed.
