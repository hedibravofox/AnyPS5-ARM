# libSceAgcDriver

## remove [Hardware f32 flush on KosmicKrisp]

## remove [Background link-time-optimized relink of library pipelines]

## remove [Pixel interlock on a device without atomic buffer device addresses]

## change [Global atomics on buffer device addresses]

- [Global atomics on buffer device addresses](../../../core/libs/prx/libSceAgcDriver/tests/execution/GlobalAtomics.cpp) (libSceAgcDriver) - in [Metal text](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) a flat atomic is an atomic function on a device pointer. No test makes several threads update one address: `agc_driver_global_atomics` gives every lane its own address. With `APS5_SHADER_BACKEND=spirv` the update is a load and a store, so concurrent updates to one address are lost.

# shader

## add Functional

- [Ordered pixel shaders in Metal text](../../../core/shader/recompiler/MslBackend/src/MslEmitter.cpp) (shader recompiler) - a pixel shader with DB_SHADER_CONTROL.PRIMITIVE_ORDERED_PIXEL_SHADER has no Metal text: the emitter refuses it with `ordered pixel shader`. No test draws one on Metal.

## remove [Wave LDS ordering on AMD's proprietary driver]

## remove [LDS atomic fences on AMD's proprietary driver]

## change [Wave LDS ordering on MoltenVK]

- [Wave LDS ordering in SPIR-V](../../../core/shader/recompiler/SpirvBackend/src/SpirvFlowEmitter.cpp) (shader recompiler) - one guest wave's LDS accesses are ordered by a subgroup-scope `OpMemoryBarrier`, which becomes a simdgroup-scope `atomic_thread_fence` with no execution barrier, relying on a 32-lane simdgroup running in lockstep, which Metal does not guarantee. The subgroup-scope `OpControlBarrier` cannot be used: SPIRV-Cross widens a barrier's execution scope to its memory scope, so it became a `threadgroup_barrier`, which waves in a branch paired with other waves' barriers. Measured on an M1 Pro (MoltenVK 1.4.2) only ([LdsTreeReduction.cpp](../../../core/libs/prx/libSceAgcDriver/tests/execution/LdsTreeReduction.cpp), [LdsSubwordStoreBranch.cpp](../../../core/libs/prx/libSceAgcDriver/tests/execution/LdsSubwordStoreBranch.cpp)).
