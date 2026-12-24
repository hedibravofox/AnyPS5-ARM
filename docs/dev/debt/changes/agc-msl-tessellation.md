# libSceAgcDriver

## add Functional

- [Tessellation stages on Metal text](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (libSceAgcDriver, macOS) - tessellated pipelines use the Metal text of their local, control and evaluation stages; `APS5_MSL_TESSELLATION=0` or a stage without Metal text stops the pipeline with `cannot run on Metal`, the program and the reason. Programs without Metal text: merged hull programs (no game log shows one yet), control programs that touch memory or read outputs before their last barrier, and evaluation programs that feed a geometry stage. The Metal backend throws for an indirect draw with these stages; the driver never sends one, since it reads the records of tessellated indirect draws on the CPU. Closes when: the `agc_driver_tessellation_text_*` tests run in CI and the listed programs have Metal text. Labels: code, macos
