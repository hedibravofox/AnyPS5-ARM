# libc

## add Functional

- [Checked copy through the kernel on macOS](../../../core/libs/prx/libc/src/General.cpp) (libc) - `CopyGuestBytes` falls back to `mach_vm_read_overwrite` when the in-process copy is refused or `APS5_GUEST_COPY_SYSCALL=1` is set. The kernel copy fails on a page the write watch has closed for a read trap, because no fault is raised that the watch could serve, so the copy reports failure for memory a plain read would reach. The switch is therefore not a full replacement for the in-process copy.
