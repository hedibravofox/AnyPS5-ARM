# libSceAgcDriver

## add Functional

- [Metal depth bounds test](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver, macOS) - the Metal backend reports `depthBounds` from macOS 26, where the render encoder has `setDepthTestMinBound:maxBound:`, and not before; there the driver's emulation applies, which does not cover a depth bounds test together with depth testing. Metal takes bounds inside [0, 1] only, so the backend clamps them. The test covers one-sample D32 targets with and without a stencil plane; two samples and D16 are not tested. Closes when: those are tested and macOS before 26 has a path for depth bounds with depth testing.
