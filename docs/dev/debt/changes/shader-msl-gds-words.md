# shader

## add Functional

- [Atomics and 8- and 16-bit access on GDS in MSL](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader, macOS) - MSL covers `ds_append`, `ds_consume`, `ds_ordered_count` and whole-dword loads and stores on GDS. A program with a GDS atomic, or an 8- or 16-bit GDS load or store, stays on SPIR-V. No game or test has needed one yet. Closes when: those operations are written as MSL. Labels: code, macos
