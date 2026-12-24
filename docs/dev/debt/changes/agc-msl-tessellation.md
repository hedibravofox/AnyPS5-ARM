# libSceAgcDriver

## add Functional

- [Tessellation stages on Metal text](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (libSceAgcDriver, macOS) - tessellated pipelines use the Metal text of their local, control and evaluation stages only with `APS5_MSL_TESSELLATION=1`, because its tests have passed only in one supervised run on an Apple M5 Pro and no title has been drawn with it. A pipeline keeps SPIR-V for all three stages when one of them has no Metal text: merged hull programs, control programs that touch memory or read outputs before their last barrier, and evaluation programs that feed a geometry stage. The Metal backend throws for an indirect draw with these stages; the driver never sends one, since it reads the records of tessellated indirect draws on the CPU. Closes when: the `agc_driver_tessellation_text_*` tests run in CI, the switch is on by default and the listed programs have Metal text. Labels: code, macos
