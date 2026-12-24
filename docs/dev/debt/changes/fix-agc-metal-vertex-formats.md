# libSceAgcDriver

## add Functional

- [Vertex formats Metal cannot fetch](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkan.mm) (libSceAgcDriver) - a typed vertex fetch of a USCALED or SSCALED format, or of 10_10_10_2 UINT and SINT, throws `device does not support vertex format`: Metal has no vertex format that returns these values, and the vertex shader does not unpack them itself. 11_11_10 FLOAT (guest format 36) throws too, although Metal has a format for it, because no test reads it yet
