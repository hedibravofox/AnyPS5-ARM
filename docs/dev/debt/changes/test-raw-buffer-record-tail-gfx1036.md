# shader

## remove [Guest memory load guards]

# libSceAgcDriver

## add Functional

- [Byte and short loads in a partial last dword](../../../core/libs/prx/libSceAgcDriver/Graphics/src/ShaderAddressResources.cpp) (libSceAgcDriver) - read 0 through the direct-buffer path on an RTX 5090, where RDNA2 returns the bytes: the host range counts whole dwords (with `APS5_NO_EXACT_ROBUST_LOADS` also below 4 bytes); AMD's Vulkan driver returns them. On gfx1036 (driver 32.0.21045.29003, [hardware oracle](../HW_ORACLE.md), wave32 and wave64) a raw V# (stride 0, `OOB_SELECT` 3) returns a byte or short load when `offset + size <= NUM_RECORDS` and dword k of a dword load when `offset + 4k + 4 <= NUM_RECORDS`, else 0 with no partial bytes; `OOB_SELECT` 0 returns 0, 1 and 2 skip the offset check. [BufferRawRecordTail](../../../core/libs/prx/libSceAgcDriver/tests/execution/BufferRawRecordTail.cpp) pins this at aligned offsets except these loads. Closes when: they read their bytes on every device.
