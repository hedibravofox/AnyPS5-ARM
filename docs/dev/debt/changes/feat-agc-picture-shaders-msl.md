# libSceAgcDriver

## add Functional

- [FSR 1 as MSL](../../../core/libs/prx/libSceAgcDriver/fsr_msl.cmake) (libSceAgcDriver, macOS) - attribution, not a gap: the FSR 1 MSL is generated at build time from the HLSL side of `ffx_a.h` and `ffx_fsr1.h` in `3rdparty/FidelityFX-FSR`, unmodified copies of AMD's FidelityFX FSR v1.0.2 at commit [a21ffb8f6c13233ba336352bdff293894c706575](https://github.com/GPUOpen-Effects/FidelityFX-FSR/tree/a21ffb8f6c13233ba336352bdff293894c706575) (MIT). The build step puts both files' licence notices at the top of the generated source.
