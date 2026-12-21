# libwebrtc

## add Functional

- On arm64 [VideoFrameBuffer::CropAndScale](../../../core/libs/prx/libwebrtc/src/VideoFrameBufferCropAndScale.cpp) (libwebrtc) scales with libyuv's NEON box filter, whose rounding differs from the SSSE3 kernels the x86-64 build uses (libyuv's C path differs too): a 64x64 to 48x48 scale gives other bytes than the checksum `guest_webrtc_crop_and_scale` recorded on x86-64, so the arm64 job leaves that test out. Closes when: the arm64 scale rounds as the x86-64 build does and the test runs on arm64.
