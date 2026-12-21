# libSceAgcDriver

## add Functional

- [Saved MSL translations](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalShaderCache.cpp) (libSceAgcDriver, macOS) - the Metal backend saves each SPIR-V to MSL translation under `msl/<version>` in the shader cache directory; the version is a hash of SPIRV-Cross's sources and of the translating code. Folders of older versions are never deleted. What Metal compiles from the MSL is kept only by Metal's own cache (per bundle identifier, cleared by the system at its own times), so a start after that compiles every shader again; no binary archive of ours holds it.
