# shader

## add Functional

- [Barriers only some lanes may reach](../../../core/shader/recompiler/EmitterSupport/src/BarrierFlow.cpp) (shader, macOS) - a Metal barrier that some threads of its group never reach can hang the GPU. The Metal writer refuses a lane-ordered LDS atomic whose rounds only some lanes reach. The barriers it adds between LDS accesses, and the program's own `s_barrier`, are only reported in `[barrier-flow]` lines. Two cases are open: a wave64 program on 32-lane SIMD groups that runs one lane per thread with 33 to 64 threads in a group waits with the whole group, so a value equal within one SIMD group is not enough; and a wave that ends early, which the console leaves out of `s_barrier`, still counts for Metal. GTA V has four programs whose `s_barrier` follows a branch on a wave vote; they run today, and nobody has checked that every wave takes that branch. Closes when: such programs are shown to be safe, refused, or written without the wait. Labels: code, macos
