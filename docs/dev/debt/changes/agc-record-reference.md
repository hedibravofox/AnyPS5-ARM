# libSceAgcDriver

## add Functional

- [Reference record of checked shaders](../../../core/libs/prx/libSceAgcDriver/Execution/src/MslReference.cpp) (libSceAgcDriver, macOS) - `APS5_RECORD_REFERENCE` writes what SPIR-V and Metal computed for each dispatch and draw, but nothing reads the record yet. Dispatches and draws that `APS5_VERIFY_MSL` does not compare (tessellated, multisampled, layered or memory-writing draws, split dispatches) only get a line with the reason. Two SPIR-V runs of one dispatch or draw can agree by chance although its result varies from run to run; it is then recorded as fixed. Closes when: a run with Metal text alone compares itself with the record. Labels: code, macos
