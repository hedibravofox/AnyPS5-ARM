# libSceAgcDriver

## change [Fragment shader interlock pipelines]

- [Fragment shader interlock pipelines](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (libSceAgcDriver): a pipeline whose fragment shader declares an interlock capability is never built from graphics pipeline libraries and never takes the dynamic color write mask, so it is compiled whole at the draw. No test counts overlapping updates of one pixel on Metal.
