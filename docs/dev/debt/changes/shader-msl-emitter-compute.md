# shader

## add Functional

- [MSL emitter](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - with `APS5_SHADER_BACKEND=msl` on the Metal backend, compute programs are written as MSL from the IR and that MSL reaches Metal. Wave operations use simdgroups, wave64 ones at two guest lanes per invocation. Address accesses, scalar buffer reads, flattened SRT reads and 32-bit image reads and stores in every runtime mode follow the SPIR-V path. Not written: indirect branches, LDS, barriers, image sampling, gathers, queries and atomics, packed, 16-bit or table image accesses, flat accesses, half or 64-bit floats, transcendental or division opcodes, 64-bit, float and wrapping address atomics, and formatted, coherent, sub-dword or GPU-descriptor buffer accesses. Programs not written keep SPIR-V. Equal results are measured per dispatch (`APS5_VERIFY_MSL`), not proven. Closes when: every compute opcode is written and the SPIR-V path is gone. Labels: code, macos
