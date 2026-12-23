# libc

## add macOS

- [Guest arena in the shared region](../../../core/libs/prx/libc/src/GuestArena.cpp) (libc) - on native arm64 (macOS 27.3) the kernel shows one readable region from 0x2ea000000 to 0xfc0000000, but the shared cache ends near 0x350e00000 and the rest is an empty placeholder without access. A fixed `mmap` replaces it (`HostRegion::MapUnused`). The arena still counts the whole region as host memory, so a fixed guest map between about 0x350e00000 and 0x7ffffc000 (about 18 GiB) fails although the host has room. Closes when: the arena reserves the empty part of the shared region for the guest.
