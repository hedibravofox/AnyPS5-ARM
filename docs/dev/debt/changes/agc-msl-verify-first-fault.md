# libSceAgcDriver

## add Functional

- [First fault in the reference check](../../../core/libs/prx/libSceAgcDriver/Execution/src/VulkanDevice.cpp) (libSceAgcDriver, macOS) - `APS5_CHECK_REFERENCE` compares the fault record exactly, first-fault address included. When two waves of one dispatch fault, either may be recorded first, so such a dispatch can show a difference that is not an MSL bug (seen in the read-only run of `agc_driver_flat_store`). Closes when: the check tells a racing first fault from a wrong one. Labels: code, macos
