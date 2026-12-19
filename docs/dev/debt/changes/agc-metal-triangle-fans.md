# libSceAgcDriver

## add Functional

- [Metal triangle fans](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalVulkanCommands.mm) (libSceAgcDriver, macOS) - Metal has no triangle fan; the Metal backend draws one as a triangle list. It refuses an indexed indirect draw of a fan and a fan pipeline with primitive restart. An indirect fan of more than 65,536 vertices is cut to its first 65,536, with no log line. The indirect form by vertex count has no test: the driver turns the test's indirect record into a direct draw. Closes when: those three forms are drawn and a test reaches the indirect path.
