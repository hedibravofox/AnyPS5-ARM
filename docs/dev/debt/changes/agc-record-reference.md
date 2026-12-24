# libSceAgcDriver

## add Functional

- [Reference record of checked shaders](../../../core/libs/prx/libSceAgcDriver/Execution/src/MslReference.cpp) (libSceAgcDriver, macOS) - `APS5_RECORD_REFERENCE` writes what SPIR-V and Metal computed for each dispatch and draw, and `APS5_CHECK_REFERENCE` compares a run with Metal text alone with it. Dispatches and draws that `APS5_VERIFY_MSL` does not compare (tessellated, multisampled, layered or memory-writing draws, split dispatches) only get a line with the reason and stay unchecked. A result that varies between the SPIR-V runs is only checked when `APS5_REFERENCE_REPEAT` names it and it settles on few values; a fault that swaps one listed value for another is not seen. Neither the textures nor the buffers a run reads are recorded, so only the first difference is certain: a later one can be its consequence. Closes when: every dispatch and draw kind is compared. Labels: code, macos
