# libSceAgcDriver

## add Process exit

- [Abort at exit after a frame replay on Metal](../../../core/libs/prx/libSceAgcDriver/tools/FrameReplay.cpp) (libSceAgcDriver) - about one office replay in 40 (`agc_frame_replay --repeat 1 --flips 1` with `--dump` regions, Metal backend, macOS 27.3, Apple M5 Pro) aborts after the replay has finished and written its output, with `mutex lock failed: Invalid argument` (exit 134). The abort happened once with argument slices on and once with `APS5_METAL_ARGUMENT_SLICES=0`. It also happens with the exit-time profile output fix (`forget the profile output once its static is destroyed`) in place, so a different object is locked after its static was destroyed. Which mutex is not known; no backtrace was taken.
