# libSceAgcDriver

## remove [Hardware f32 flush on KosmicKrisp]

## remove [Background link-time-optimized relink of library pipelines]

## remove [Pixel interlock on a device without atomic buffer device addresses]

## change [Global atomics on buffer device addresses]

- [Global atomics on buffer device addresses](../../../core/libs/prx/libSceAgcDriver/tests/execution/GlobalAtomics.cpp) (libSceAgcDriver) - in [Metal text](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) a flat atomic is an atomic function on a device pointer. No test makes several threads update one address: `agc_driver_global_atomics` gives every lane its own address.

# shader

## add Functional

- [Ordered pixel shaders in Metal text](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader recompiler) - a pixel shader with DB_SHADER_CONTROL.PRIMITIVE_ORDERED_PIXEL_SHADER has no Metal text: the emitter refuses it with `ordered pixel shader`. No test draws one on Metal.

## remove [Wave LDS ordering on AMD's proprietary driver]

## remove [LDS atomic fences on AMD's proprietary driver]

## change [Wave LDS ordering on MoltenVK]

- [Wave LDS ordering](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader recompiler) - one guest wave's LDS accesses are ordered by a `simdgroup_barrier`, or a `threadgroup_barrier` when the workgroup is one wave. Metal requires every thread of the group to reach such a barrier. A program in which only some lanes reach one is not refused, unless it returns the old values of lane-ordered atomics: the `[barrier-flow]` lines only report it, and its result is undefined. No game is known to depend on it. Covered by [LdsTreeReduction.cpp](../../../core/libs/prx/libSceAgcDriver/tests/execution/LdsTreeReduction.cpp) and [LdsSubwordStoreBranch.cpp](../../../core/libs/prx/libSceAgcDriver/tests/execution/LdsSubwordStoreBranch.cpp). Closes when: such programs order their accesses without a barrier that only some lanes reach.
