# libSceAgcDriver

## add Functional

- [Internal shaders in two languages](../../../core/libs/prx/libSceAgcDriver/Graphics/src/InternalShader.cpp) (libSceAgcDriver, macOS) - the driver's own small shaders that are ported to MSL still have their GLSL source and SPIR-V, which `APS5_INTERNAL_SHADERS=spirv` selects; `agc_driver_internal_shaders` compares both versions. Remove when: MSL is the default for game shaders and a full test run of `main` has passed with it; one commit then deletes the GLSL files, their build steps, the switch and its row in ENVIRONMENT.md, and the test keeps its CPU reference.
