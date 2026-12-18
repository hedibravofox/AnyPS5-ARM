# libkernel

## add Functional

- [getrusage](../../../core/libs/prx/libkernel/System/src/Process.cpp) (libkernel) - `RUSAGE_CHILDREN` on Linux and macOS is the host `getrusage(RUSAGE_CHILDREN)`, so it also counts host helpers the runtime reaps, such as the [URL opener](../../../core/libs/prx/libSceSystemService/HostUrlLauncherPosix.cpp). Console child accounting is unverified.
