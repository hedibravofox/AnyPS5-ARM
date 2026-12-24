# shader

## change [s_barrier in vertex-path programs]

- [s_barrier in vertex-path programs](../../../core/shader/recompiler/EmitterSupport/src/ProgramRequirements.cpp) (recompiler) - emits no instruction when the program has no LDS or GDS access and no memory write or atomic, so no wave of the subgroup can observe another, or when the barrier runs before every memory access of the program (it is on the entry's straight-line path with no load, store, atomic, image or LDS access ahead of it), so it orders nothing; the `GS_ALLOC_REQ` such a barrier orders on NGG passthrough programs is already dropped on the vertex path. Neither the SPIR-V Vertex execution model nor a Metal vertex function has a workgroup barrier; the Metal compiler accepts one there without an error. Other programs with LDS, GDS or memory writes throw. Not measured on hardware
