# libSceAgcDriver

## change [Depth plane read in a compute pass]

- [Depth plane read in a compute pass](../../../core/libs/prx/libSceAgcDriver/Graphics/src/DepthSurface.cpp) (libSceAgcDriver) - a D32 plane is read into its storage image by `DepthToStorage.metal` (a texture read, bits stored unchanged), where `main`'s copy moves the bits without a shader read. Whether the read keeps subnormals, signed zeros and NaN payloads on an Apple GPU was not measured. `APS5_NO_DEPTH_TRANSFER_PASS=1` restores the exact copy. D16, stencil, multisampled, layered and `TakeStorage` copies and every copy back into the depth plane keep the copy.
