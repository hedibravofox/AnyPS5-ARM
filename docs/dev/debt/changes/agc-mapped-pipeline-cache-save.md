# libSceAgcDriver

## add Functional

- [Pipeline cache saves from a buffer](../../../core/libs/prx/libSceAgcDriver/Graphics/src/PipelineCache.cpp) (libSceAgcDriver) - a pipeline cache save has the driver copy the whole cache into a host buffer before the file is written, so host memory rises by the size of the cache for the length of each save, and free host memory is not checked before a save.
