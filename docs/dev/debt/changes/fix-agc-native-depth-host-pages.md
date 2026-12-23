# libSceAgcDriver

## add Functional

- [Driver stores on 16 KB host pages](../../../core/libs/prx/libSceAgcDriver/Execution/src/GuestMemory.cpp) (libSceAgcDriver) - on native arm64 the write watch sees 16 KB host pages, so a driver store through `StoreOwnBytes` dirties its whole host page, and the 4 KB pages beside the stored bytes cannot be proven unstored afterwards. A native depth publication then treats their GPU depth as possibly overwritten by the guest and retires the surface (`agc_driver_native_depth_publication`, the DriverSame cases). A guest store into one 4 KB page has the same effect on its host-page neighbours whenever another plane was really rewritten. Closes when: a driver store marks only the 4 KB pages it wrote, and the publication keeps the GPU depth of host-page neighbours whose bytes still match the guest
