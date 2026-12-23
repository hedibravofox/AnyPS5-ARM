# libSceAgcDriver

## add Functional

- [Mock image commands in the Metal tests](../../../core/libs/prx/libSceAgcDriver/tests/MetalBufferDouble.hpp) (libSceAgcDriver) - On macOS, tests that record image copies, blits, resolves and clears on a mock device, or watch them through a wrapped device lookup, reach their mock through test-only hooks (`TestHooks::copyBufferToImage`, `copyImageToBuffer`, `copyImage`, `blitImage`, `resolveImage`, `clearColorImage`, `clearDepthStencilImage`) and `MockCommandProcScope`, with every layout passed as general. Users: `Graphics.cpp`, `DepthSurfaceReuse.cpp`, `Recorder.cpp` (storage upload probe). They move to a real Metal device before the Vulkan layer is removed.
