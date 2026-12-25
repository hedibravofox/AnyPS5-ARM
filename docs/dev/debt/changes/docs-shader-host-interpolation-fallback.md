# shader

## add Functional

- [Interpolation without a geometry stage](../../../core/shader/recompiler/Recompiler.cpp) (recompiler, macOS) - on a device without `geometryShader` (MoltenVK, the Metal backend), a pixel shader that `HostInterpolationChecker::Lower` refuses gets made-up values with no log line, not the generated tessellation stages. I/J read outside their own `v_interp` pair become 0, `v_interp_mov_f32` P10 and P20 become 0, and P0 of an input that is not flat is the interpolated value. With `VK_KHR_fragment_shader_barycentric` built-ins, plain I/J reads at the default position are exact; per-vertex parameters, and I/J at an offset or a sample position, are still made up. The route was turned off because MoltenVK rejects clip distances from the tessellation evaluation stage. Closes when: these shaders use the tessellation stages, or a live read that would be replaced throws with the shader address and the instruction.
