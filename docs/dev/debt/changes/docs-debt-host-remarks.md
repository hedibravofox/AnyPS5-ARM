# libc

## change [ANYPS5_LOG_FILE](../../../core/libs/prx/libc/src/LogFile.cpp) (libc) puts no limit on t

- [ANYPS5_LOG_FILE](../../../core/libs/prx/libc/src/LogFile.cpp) (libc) puts no limit on the size of the file and does not rotate it, and a child process the title starts with the standard streams inherited keeps writing into the copy pipes, so after the title exits its writes fail (`SIGPIPE`). The pipes also hold up to 1 MiB (64 KiB when the host refuses the larger size), after which a writer waits for the copy threads. Closes when: a size cap and a handover of the streams to children are designed.

## change [ANYPS5_LOG_FILE](../../../core/libs/prx/libc/src/LogFile.cpp) (libc) writes a line that

- [ANYPS5_LOG_FILE](../../../core/libs/prx/libc/src/LogFile.cpp) (libc) writes a line that one `write` call produced to the file whole, but two threads that write lines longer than `PIPE_BUF` (512 bytes) to the same stream can still interleave inside that stream's pipe before the copy reads it, as a terminal shows too. Closes when: the standard streams are serialised per line before they reach the pipe.

# libkernel

## change [makecontext]

- [getcontext and setcontext](../../../core/libs/prx/libkernel/System/src/UserContext.cpp) (libkernel) and [makecontext](../../../core/libs/prx/libSceLibcInternal/UserContext.cpp) (libSceLibcInternal) use the exception handlers' `ucontext_t`: `mcontext` at 0x40, `mc_len` 1152, `mc_rip` at 0xe0, `mc_rsp` at 0xf8, `uc_link` at 0x4c0. The ports of PPSA99680 and PPSA99690 report `mc_len` 1152 and 1216 bytes written by `getcontext` on firmware 9.00, and set their fibers' `mc_rip` and `mc_rsp` there. `uc_stack` at 0x4c8 follows FreeBSD 11's order after `uc_link`, not measured; PPSA99039's OpenSSL `ASYNC`, built for FreeBSD's 0x10 layout, does not call these at start. `getcontext` writes and `setcontext` reads the 0x4c0 bytes before `uc_link`; unwritable or unreadable pointers fail with `EFAULT` (14) via checked guest copies.

## change [IP_ADD_MEMBERSHIP and IP_DROP_MEMBERSHIP on Linux and macOS]

- [IP_ADD_MEMBERSHIP and IP_DROP_MEMBERSHIP ](../../../core/libs/prx/libkernel/Socket/src/SocketOptions.cpp) (libkernel) - a join or drop the host refuses with `ENODEV` fails with `EADDRNOTAVAIL`, as FreeBSD 11.4's [`inp_join_group`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/netinet/in_mcast.c#L2041-L2042) does when it finds no multicast interface. The console was not measured without a network.

## remove [flock on Linux]

# libSceNetCtl

## change [sceNetCtlGetInfo](../../../core/libs/prx/libSceNetCtl/Export.cpp) (libSceNetCtl) finds 

- [sceNetCtlGetInfo](../../../core/libs/prx/libSceNetCtl/Export.cpp) (libSceNetCtl) finds the host's default route in the routing table read with `sysctl(NET_RT_FLAGS, RTF_GATEWAY)`, where an interface-scoped default route ranks after the unscoped one

# libSceLibreSsl3

## change [EVP_EncryptUpdate, EVP_DecryptUpdate and EVP_CipherUpdate]

- [EVP_EncryptUpdate, EVP_DecryptUpdate and EVP_CipherUpdate](../../../core/libs/prx/libSceLibreSsl3/src/EvpCipherUpdate.cpp) (libSceLibreSsl3) - nothing is checked on the console, and firmware revisions that ship an older LibreSSL are not covered. Imports bind by NID alone, so libSceLibreSsl and libSceLibreSsl3 importers both reach whichever of the two modules the loader searches first. The updates follow [LibreSSL 4.0.0](https://github.com/libressl/openbsd/blob/ce488b78e0bd994780569df718596b9776ff681a/src/lib/libcrypto/evp/evp_cipher.c) `evp_cipher.c` over libSceLibreSsl's 2.5.4 `EVP_CIPHER_CTX`, whose `buf_len` stands for 4.0.0's `partial_len`, and queue their errors in the libSceLibreSsl queue. A null context, cipher or `outl`, a cipher without `do_cipher`, and a null buffer that a non-custom cipher or a copy would read or write, which LibreSSL dereferences, throw. Closes when: compared with the console.

# libSceUsbStorage

## change [the host passthrough]

- [the host passthrough](../../../core/libs/prx/libSceUsbStorage/src/HostVolumes.cpp) (libSceUsbStorage) - only with `APS5_USB_STORAGE_PASSTHROUGH` set; without it no device volume is scanned. The folder named by `ANYPS5_STORAGE_FOLDER` is mounted either way; it is not a device, so it is not a real USB mass-storage passthrough. The devices are the FAT and exFAT volumes the host mounted from USB mass-storage devices: macOS has no source for them yet, so none is listed. `sceUsbStorageInit` scans the host and a service thread rescans it once a second; a volume keeps its id, the lowest free of eight slots, while it stays mounted, and `/mnt/usb<id>` resolves to its current root until a scan drops it or `sceUsbStorageTerm`. How the console numbers its devices is unknown. Closes when: measured on a PS5

# libSceNKWebKit

## change [WTF accumulated logs and dataLogFString]

- [WTF accumulated logs and dataLogFString](../../../core/libs/prx/libSceNKWebKit/src/WtfAssert.cpp) (libSceNKWebKit) - `WTFLogWithLevel` does not yet accumulate, `dataLogFString` shares `dataLogF`'s sink (stderr) where the PlayStation `dataFile()` is stdout, and console execution is unverified. Otherwise `WTFLog` on an `OnWithAccumulation` (2) channel appends the formatted line, newline-terminated, to a locked accumulator and stderr; `getAndResetAccumulatedLogs` returns it as an 8-bit `WTF::String` (empty, non-null when unset) and clears it, following [Assertions.cpp](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WTF/wtf/Assertions.cpp#L407-L501) and [DataLog.cpp](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WTF/wtf/DataLog.cpp#L151-L196). Closes when: compared with a console module.
