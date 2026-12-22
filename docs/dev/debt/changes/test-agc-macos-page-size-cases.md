# libSceAgcDriver

## add Functional

- [Decommitted 4 KiB page on hosts with larger pages](../../../core/libs/prx/libSceAgcDriver/tests/execution/PartiallyResidentSnapshot.cpp) (libSceAgcDriver) - `agc_driver_partially_committed_volume_page_samples`, which samples a 3D view after one 4 KiB page of a committed slab is decommitted, runs only on hosts with 4 KiB pages. On a host with larger pages, such as arm64 macOS with 16 KiB, it skips, because the host cannot decommit 4 KiB. Closes when: the test decommits a whole host page, or the guest arena can leave 4 KiB of a larger host page unbacked.
