# shader

## add Functional

- [Texel offsets on Metal](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - image samples and gathers take a 6-bit signed texel offset per axis (-32 to 31). Metal applies offsets only from -8 to 7, so an offset outside that range gives wrong texels: a 2D gather with a y offset of 14 read other rows in `agc_driver_image_gather_offset` before the test was kept to -8 to 7. RDNA2 (gfx1036, [hardware oracle](../HW_ORACLE.md)) moves a sample by every offset of the 6-bit range. Closes when: offsets outside -8 to 7 move the coordinate by the right number of texels on Metal. Labels: code, macos
