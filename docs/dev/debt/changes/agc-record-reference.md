# libSceAgcDriver

## add Functional

- [Reference record of checked shaders](../../../core/libs/prx/libSceAgcDriver/Execution/src/MslReference.cpp) (libSceAgcDriver, macOS) - `APS5_CHECK_REFERENCE` compares a run with Metal text alone with what `APS5_RECORD_REFERENCE` wrote. Not covered: dispatches and draws that `APS5_VERIFY_MSL` does not compare (layered or memory-writing draws, passes that end with a copy of depth sample locations, split dispatches) only get a line with the reason. A result that varies between SPIR-V runs is checked only when `APS5_REFERENCE_REPEAT` names it and it settles on few values; a fault that swaps one listed value for another is not seen. A varying result in a multisampled target is not put back during a check, so later draws that read it count as starting from other memory. What a run reads is not recorded, so only the first difference is certain. Closes when: every dispatch and draw kind is compared. Labels: code, macos
