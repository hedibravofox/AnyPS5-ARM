# libSceAudio3d

## add Functional

- On arm64 the [report](../../../core/libs/prx/libSceAudio3d/Export.cpp) (libSceAudio3d) a guest handler receives carries libc's host argument list: its register offsets read `0xffffffff` and it has no register save area, so `va_arg` takes every argument from the host's 8-byte slots, where x86-64 gives offsets of `0x30` and the six named arguments' save area. A handler that reads the list with `va_arg` sees the same values; one that reads the fields directly, or an argument wider than 8 bytes, does not. libSceAudioPropagation's reports work the same way. Closes when: the translator builds the console's argument list for these calls.
