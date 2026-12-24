# libSceAgcDriver

## add Functional

- [Incomplete patches](../../../core/libs/prx/libSceAgcDriver/Execution/include/MetalTessellationSetup.hpp) (libSceAgcDriver) - on the Metal backend the vertices of a tessellated draw after its last complete patch are dropped, per instance, as Vulkan and Direct3D do. What the console does with a vertex count that is no multiple of the patch's control points is not measured.
