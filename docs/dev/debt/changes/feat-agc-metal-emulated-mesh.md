# shader

## add Functional

- [Mesh programs in MSL](../../../core/shader/recompiler/MslBackend/src/MslMesh.cpp) (shader, macOS) - a mesh program runs as an MSL kernel that stores its vertices and triangles, and an MSL vertex function draws them. Not written: point and line output, captured geometry input, and viewport index, clip distance, cull distance and point size outputs. Indirect draws of such programs are refused. Closes when: these outputs and indirect draws work, or no title uses them on macOS. Labels: code, macos
