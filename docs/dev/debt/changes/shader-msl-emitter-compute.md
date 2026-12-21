# shader

## add Functional

- [MSL emitter](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - with `APS5_SHADER_BACKEND=msl` on the Metal backend, compute programs are written as MSL from the IR and that MSL reaches Metal. Flow is structured from merge and continue blocks; wave operations use simdgroups, wave64 ones at two guest lanes per invocation. Address accesses use the BDA table, fault buffer, written and store pages as SPIR-V does, without anchored or grouped reads. Indirect branches, LDS, barriers, images, flat accesses, half or 64-bit floats, transcendental or division opcodes, 64-bit, float and wrapping address atomics, and formatted, coherent, sub-dword or GPU-descriptor buffer accesses are not written. Programs not written keep SPIR-V, counted in `[msl-emitter] not yet` lines. Pictures equal to the SPIR-V path's are measured per scene, not proven. Closes when: every compute opcode is written and the SPIR-V path is gone. Labels: code, macos
