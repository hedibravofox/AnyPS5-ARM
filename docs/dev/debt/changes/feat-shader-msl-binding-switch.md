# libSceAgcDriver

## add Functional

- [Frame replay of host memory](../../../core/libs/prx/libSceAgcDriver/tools/FrameReplay.cpp) (libSceAgcDriver, macOS) - a capture whose GPU-visible host ranges lie where the replaying process has its own memory stops with `cannot map ... GPU-visible host ranges`. The system places that memory at random, so another start may work: a Minecraft capture started at the 9th try once and after 28 failed ones another time.
