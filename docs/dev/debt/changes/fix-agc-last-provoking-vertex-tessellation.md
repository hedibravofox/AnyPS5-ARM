# libSceAgcDriver

## add Functional

- [Last provoking vertex without VK_EXT_provoking_vertex](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (libSceAgcDriver) - mesh and tessellation paths still throw when the pixel shader shows the provoking vertex. Other draws are drawn from an index list the CPU writes for every draw, in which each primitive starts with its last vertex; an indirect draw reads its records on the CPU first, and neither uses a draw recipe. The cost is not measured. A pixel shader that reads barycentrics gets them back in the console's vertex order for triangles and throws for lines; the order in every second triangle of a strip is not checked. On Metal a triangle list or strip whose pixel shader reads a flat input also at P0, and a pixel shader that needs emulated barycentrics, stop with `cannot run on Metal`, the program and the reason; no game log shows one yet.
