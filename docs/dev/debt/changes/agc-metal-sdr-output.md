# libSceAgcDriver

## add Functional

- [Metal backend output range](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanPresent.mm) (libSceAgcDriver, macOS) - the Metal backend offers its window surface only with sRGB colour spaces, so the driver never builds an HDR10 swapchain there and a title's HDR output is tone-mapped to SDR; `vkSetHdrMetadataEXT` is not implemented. The window's layer is given no colour space or extended range. Closes when: the surface offers `VK_COLOR_SPACE_HDR10_ST2084_EXT` on an HDR display and sets the layer's colour space and metadata.
