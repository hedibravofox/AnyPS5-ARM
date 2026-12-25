# libSceAgcDriver

## remove [Triangle strips through the barycentric tessellation stages]

## change [Partial rect-list primitives]

- [Partial rect-list primitives](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Draw.cpp) (libSceAgcDriver) - a rect-list draw whose vertex or index count is not a multiple of 3 draws its complete rectangles and leaves out the 1 or 2 vertices after them. What the console draws for the incomplete rectangle is not measured; Palworld (PPSA23126) draws 4 vertices × 9 instances as a rect list when its character creation opens.

## change [Tessellation followed by an NGG geometry stage]

- [Tessellation followed by an NGG geometry stage](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Draw/Draw.cpp) (libSceAgcDriver) - a draw with `HS_EN` and `GS_EN` in `VGT_SHADER_STAGES_EN` (Crimson Desert, PPSA25286) throws: the only route so far captured the tessellated triangles in a generated geometry shader, which Metal does not have. It threw on Metal before too, for want of geometry shaders. Closes when: the evaluation program's Metal text writes the triangles for the geometry half itself.

## change [PA_SU_SC_MODE_CNTL.PROVOKING_VTX_LAST]

- [PA_SU_SC_MODE_CNTL.PROVOKING_VTX_LAST](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (libSceAgcDriver) is not measured on the console: bit 19 selects Vulkan's last-vertex mode per opengnm's `flatshade_first`; rect-list flat inputs come from vertex 0, or 2 in last mode; a geometry program gets strip and fan triangles in an RX 6700 XT's order per mode, and in last mode its primitives take flat inputs and layer from their last index, keeping per-vertex order; a flat input without pass-through read only via `v_interp_mov_f32` P10 (P20) is the provoking vertex's (#1413; first (last) mode throws). Without `VK_EXT_provoking_vertex`, last mode throws only when a pixel shader input could show which vertex provokes (a flat input, a P10 flat read, or a per-vertex or custom per-vertex input) or another stage writes the layer or viewport index per vertex; otherwise the draw uses first mode, since the provoking vertex then selects nothing it reads or writes. With the extension, last mode throws for tessellation, explicit per-vertex flat inputs, and triangle strips whose pixel shader reads a vertex slot (`v_interp_mov_f32`, or 16-bit interpolation until checked), as odd triangle order varies by device.
