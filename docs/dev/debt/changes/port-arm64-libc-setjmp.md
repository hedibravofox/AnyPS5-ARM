# libc

## add Functional

- On arm64 [setjmp, longjmp, _setjmp and _longjmp](../../../core/libs/prx/libc/src/JumpBuffer.cpp) (libc) and libkernel's [sigsetjmp and siglongjmp](../../../core/libs/prx/libkernel/System/src/SignalSets.cpp) work only for a translated guest caller. They read and write the registers of the guest call running on the thread through the translator's runtime, so a call from host code, or from a process the translator did not build, throws not-implemented. Closes when: no host code calls them on arm64.
