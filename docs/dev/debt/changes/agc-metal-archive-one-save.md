# libSceAgcDriver

## add Functional

- [Metal pipeline archive](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalPipelineArchive.mm) (macOS) - a GTA V start ended inside `-[MTLBinaryArchive serializeToURL:error:]`: after writing a grown 74 MB archive, Metal read it back and threw `std::out_of_range` on one of its own threads, which the driver cannot catch. It did not reproduce without the game. Each save now writes only the pipelines added since the last one, so Metal never reads back a grown archive, but a crash in Metal's read-back would still end the game
- [Metal pipeline archive](../../../core/libs/prx/libSceAgcDriver/Execution/src/MetalPipelineArchive.mm) (macOS) - archives are never merged, because Metal cannot copy pipelines from one archive into another; a start keeps the newest 32 segments and deletes older ones, so pipelines only an older segment held are compiled again
