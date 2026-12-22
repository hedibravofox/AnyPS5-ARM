# shader

## add Functional

- [MSL emitter](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - with `APS5_SHADER_BACKEND=msl` on the Metal backend, compute programs are written as MSL from the IR and reach Metal. Wave operations use simdgroups, wave64 at two guest lanes per invocation. Not written: indirect branches, LDS atomics, LDS in device memory, sampling of converted cube images, depth compares, 1D, 3D, offset or LOD gathers, image queries and atomics, packed, 16-bit or table image accesses, flat accesses, other packed half operations, 64-bit floats, the exact reciprocal, other transcendental or division opcodes, 64-bit, float and wrapping address atomics, and formatted, coherent, sub-dword or GPU-descriptor buffer accesses. Programs not written keep SPIR-V. Equal results are measured per dispatch (`APS5_VERIFY_MSL`), not proven. Closes when: every compute opcode is written and the SPIR-V path is gone. Labels: code, macos
