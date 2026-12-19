# libSceAgcDriver

## add Functional

- [Guest writes beside GPU results on 16 KiB host pages](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Texture.cpp) (libSceAgcDriver, arm64 macOS): the write watch sees a guest write per host page. Where a storage image has no pending snapshot (over 1 MiB, or stored in 64 KiB blocks), its write-back leaves every host page the guest wrote since the image's last GPU write to the guest, so the results drawn elsewhere on that page are dropped: up to 16 KiB on Apple silicon, 4 KiB on x86-64. A title that writes CPU data beside such an image on the same 16 KiB page loses results it keeps on x86-64. `agc_driver_write_back_guest_newer` and `agc_storage_import_touch` check the host page's size, not this loss; no title is known to hit it.
