# shader

## change [Shader modules built at registration]

- [Shader modules built at registration](../../../core/shader/recompiler/Recompiler.cpp) (shader recompiler) - the request field `registrationModules` asks for a pixel module that reads buffer V# words, image modes, swizzles, mip ranges, depth-compare state, export mappings and storage formats at run time, so that its pipeline library can be built when the shader is registered. The Metal driver reports no pipeline libraries and never sets it, and the Metal writer refuses it, so on macOS every pixel module is specialized at the draw and this path is unused. Closes when: the path is removed or written for Metal.
