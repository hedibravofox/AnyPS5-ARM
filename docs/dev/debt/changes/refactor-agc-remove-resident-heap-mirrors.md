# libSceAgcDriver

## remove [Storage-image results published into heap mirrors]

## change [Address stores into heap mirrors]
- [Address stores into heap mirrors](../../../core/libs/prx/libSceAgcDriver/Graphics/src/BdaResources.cpp) (libSceAgcDriver) - a FLAT/GLOBAL store into a writable heap mirror goes through one of `APS5_BDA_STORE_PAGES` 4 KiB store pages per use: the store sets its bytes in the page's store mask, and only those bytes are written back, so an atomic that leaves a byte unchanged still writes it back over a CPU write made during the use. The pending write a use notes still covers the whole heap span, so a host read or a later build over any of it waits for the use.
