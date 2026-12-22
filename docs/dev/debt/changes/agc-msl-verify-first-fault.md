# libSceAgcDriver

## add Functional

- [MSL dispatch verifier](../../../core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp) (libSceAgcDriver, macOS) - `APS5_VERIFY_MSL` compares the fault record exactly, first-fault address included. When two waves of one dispatch fault, either may be recorded first, on SPIR-V and on MSL alike, so such a dispatch can show a difference that is not an MSL bug (seen in the read-only run of `agc_driver_flat_store`). Closes when: the verifier tells a racing first fault from a wrong one. Labels: code, macos
