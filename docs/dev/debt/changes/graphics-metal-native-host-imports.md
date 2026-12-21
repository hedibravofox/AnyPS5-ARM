# libSceAgcDriver

## add Functional

- [Host import tests observe imports through a test proc](../../../core/libs/prx/libSceAgcDriver/tests/MetalBufferDouble.hpp) (libSceAgcDriver) - On macOS, tests that watch host imports by wrapping the device's function lookup (`BdaResources.cpp`, `HostImportLifetime.cpp`, `HostImportFailure.cpp`) set `MockDeviceProcScope`, so test-only hooks (`TestHooks::importHostBuffer`, `destroyBuffer`, `freeMemory`) send imports, destroys and frees through that wrapper and the Vulkan layer instead of Metal. The real-device failure test injects its failure in the hook. They move to Metal before the Vulkan layer is removed.
