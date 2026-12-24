# libSceAgcDriver

## add Opt-in draw paths

- [Rect lists that keep tessellation patches](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (agc, macOS) - a rect list whose vertex and pixel stages are MSL is drawn as two triangles per rectangle by its vertex function, which reads the vertex attributes of all three corners and, for an indexed draw, the indices from their buffers itself; an index past the end of its buffer draws vertex 0. Indirect records are rewritten by a compute pass, which splits the render pass; an indexed indirect draw reads its records on the CPU. Rect lists still run as SPIR-V tessellation patches when their vertex program has memory writes, or a layer or viewport output, and when their pixel stage reads barycentrics, emulates them, or reads per-vertex values. Closes when: those draws expand in the vertex function too, or tessellation on Metal is shown to be no slower for them. Labels: code, macos
