# libSceAgcDriver

## add Functional

- [Writable guest ranges smaller than a host page](../../../core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp) (libSceAgcDriver) - on native arm64 a Metal no-copy buffer covers whole 16 KB host pages, so a writable guest allocation that does not fill its host pages is not imported in place. Shader stores through FLAT/GLOBAL addresses into it fail as stores to a read-only BDA range, and stores through descriptors go through a mirror that needs the store-pages pipeline variant. Closes when: such a range is imported with its host-page neighbours, or its GPU stores are written back from a writable mirror
- [Resident multisampled DCC metadata on native arm64](../../../core/libs/prx/libSceAgcDriver/Graphics/src/MultisampleTarget.cpp) (libSceAgcDriver) - `agc_driver_msaa_dcc_clear_2`, `_4` and `_8` stop natively with "writes to a resident multisampled DCC target or its metadata are not implemented": the check after the first draw finds the 4 KB DCC range stored over, even with that range alone in its host page. Not seen on 4 KB hosts. Closes when: the store that marks the range is found and the three tests pass natively
