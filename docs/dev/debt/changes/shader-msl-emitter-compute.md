# shader

## add Functional

- [MSL emitter](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - with `APS5_SHADER_BACKEND=msl` on the Metal backend, a compute program is also written as MSL straight from the IR and that MSL, not the SPIR-V, reaches Metal. Only straight-line programs (one guest block) are written: no branches or loops, no LDS, images, scalar or global memory, wave operations, 64-bit floats, half floats, transcendental or division opcodes, and no formatted, coherent, sub-dword, GPU-descriptor or BDA buffer accesses, and no wave64 program on a 32-wide host subgroup. Every program not written keeps the SPIR-V path and is counted in an `[msl-emitter] not yet, <reason>` line. Its float arithmetic mirrors the fused forms SPIRV-Cross writes under safe math, but a picture equal to the SPIR-V path's is measured per scene, not proven. Closes when: every compute opcode is written and the SPIR-V path is gone. Labels: code, macos
