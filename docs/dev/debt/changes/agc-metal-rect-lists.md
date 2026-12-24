# libSceAgcDriver

## add Opt-in draw paths

- [Rect lists that keep tessellation patches](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (agc, macOS) - a direct, non-indexed rect list whose vertex and pixel stages are MSL is drawn as two triangles per rectangle by its vertex function, which reads the vertex attributes of all three corners from the vertex buffers itself. Indexed and indirect rect lists still run as SPIR-V tessellation patches, and so do rect lists whose vertex program has memory writes, or a layer or viewport output, and those whose pixel stage reads barycentrics, emulates them, or reads per-vertex values. Closes when: those draws expand in the vertex function too, or tessellation on Metal is shown to be no slower for them. Labels: code, macos
