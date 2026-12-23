# shader

## add Functional

- [Rect lists in one MSL vertex function](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - a vertex program can expand rect lists itself, without tessellation, but no pipeline asks for it yet, so rect lists still run as SPIR-V patches. Programs with vertex attributes, memory writes, or a layer or viewport output refuse it. The corner logic was checked on the CPU, not drawn. Closes when: rect-list pipelines use it and their tests pass on a GPU. Labels: code, macos
