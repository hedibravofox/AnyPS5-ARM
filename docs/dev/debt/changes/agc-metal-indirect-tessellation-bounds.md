# libSceAgcDriver

## add Functional

- [Indirect tessellated draws above the scratch limit](../../../core/libs/prx/libSceAgcDriver/Execution/include/MetalTessellationSetup.hpp) (libSceAgcDriver) - on the Metal backend an indirect tessellated draw runs its stages into scratch buffers sized before the GPU reads its arguments, for 131,072 vertex records (`IndirectTessellationVertices`). A draw whose complete patches need more vertices x instances than that is not drawn; each one is counted and logged with its vertex and instance counts (`an indirect tessellated draw of ... was not drawn`), the first 8 and then every 1024th. Splitting such a draw into passes, or sizing the scratch from the arguments, is not done. Direct tessellated draws size their buffers from the draw and have no such limit.
- [Incomplete patches](../../../core/libs/prx/libSceAgcDriver/Execution/include/MetalTessellationSetup.hpp) (libSceAgcDriver) - on the Metal backend the vertices of a tessellated draw after its last complete patch are dropped, per instance, as Vulkan and Direct3D do. What the console does with a vertex count that is no multiple of the patch's control points is not measured.
