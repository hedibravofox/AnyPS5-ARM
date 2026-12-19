# libSceAgcDriver

## add Functional

- [Metal vertex buffer limits](../../../core/libs/prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp) (libSceAgcDriver, macOS) - Metal gives a stage 31 buffer slots. The Metal backend keeps 21 of them for vertex buffers in a draw without tessellation and 14 in a tessellated draw, whose other seven hold the tessellation stages' records; a pipeline with more is refused. The tessellated limit has no test: hand-written tessellation stages do not carry the push constants the driver expects of recompiled ones. Closes when: a tessellated draw with 14 vertex buffers is tested, and a title needing more than either limit is served, for example by packing several bindings into one buffer.
