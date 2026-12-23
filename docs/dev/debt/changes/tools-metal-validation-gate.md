# libSceAgcDriver

## add Functional

- [Depth and stencil attachments](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanImages.mm) (libSceAgcDriver, macOS) - `CreateImageView` attaches the sampling view of a depth image, and its channel mapping (depth, 0, 0, 1) makes Metal drop `MTLTextureUsageRenderTarget` from the view (usage 0x15 of the texture becomes 0x11). Metal API validation then reports `RenderPass Descriptor Validation: Texture at depthAttachment has usage (0x11) which doesn't specify MTLTextureUsageRenderTarget (0x04)`, in `agc_driver_depth_bias_per_face` and `agc_driver_depth_fast_clear_submit`, and in the second also the same for `stencilAttachment`. Both tests pass. Closes when: the attachment is a view without a channel mapping and both tests run without the error.
