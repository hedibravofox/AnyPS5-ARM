# libkernel

## change [__tls_get_addr]

- [__tls_get_addr](../../../core/libs/prx/libkernel/Module/src/Tls.cpp) (libkernel, NID `vNe1w4diLCs`) throws on macOS, where the relinker binds guest modules and executables to `Aps5GuestTlsGetAddr_nid_no_patch` ([GuestTlsMacOs.cpp](../../../core/libs/prx/libkernel/Pthread/src/GuestTlsMacOs.cpp)) instead; it also throws for a null index and module 0. It reads the module word as the relinker writes it for `R_X86_64_DTPMOD64`: on Linux the glibc module ID, passed to glibc's `__tls_get_addr`. macOS imports of it are bound to the host resolver, so this export is reached there only through a lookup by NID.
