# libSceAgcDriver

## change [Fragment shader interlock pipelines]

- [Fragment shader interlock pipelines](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (libSceAgcDriver): a pipeline whose fragment shader declares an interlock capability never takes the dynamic color write mask. No test counts overlapping updates of one pixel on Metal.
