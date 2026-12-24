# libSceAgcDriver

## add Opt-in draw paths

- [Rect lists that stop](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (agc, macOS) - a rect list whose vertex and pixel stages are MSL is drawn as two triangles per rectangle by its vertex function, which reads the vertex attributes of all three corners and, for an indexed draw, the indices from their buffers itself; an index past the end of its buffer draws vertex 0. Indirect records are rewritten by a compute pass, which splits the render pass; an indexed indirect draw reads its records on the CPU. A rect list stops with `cannot run on Metal`, the program and the reason when its vertex program has memory writes, or a layer or viewport output, and when its pixel program reads barycentrics, emulates them, or reads per-vertex values or a parameter at 32 or above. No game log shows one yet. Closes when: those draws expand in the vertex function too. Labels: code, macos
