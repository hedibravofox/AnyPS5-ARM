# libSceAgcDriver

## add Functional

- [Frame captures list the driver's own stores on 16 KiB host pages](../../../core/libs/prx/libSceAgcDriver/Execution/src/GuestMemory.cpp) (libSceAgcDriver, arm64 macOS): while a capture records, `storeOwn` compares the 4 KiB pages around the driver's store to tell it from a CPU store, but the write watch reports whole host pages. On 16 KiB pages the driver's own stores are then listed as CPU writes, so a capture can hold extra pages. A CPU store over the driver's bytes is still listed. How many pages are added, and what they do to a replay, was not measured. Only captures use the comparison. `CheckOwnStoreImages` in `agc_write_tracking` fails there for this reason.
