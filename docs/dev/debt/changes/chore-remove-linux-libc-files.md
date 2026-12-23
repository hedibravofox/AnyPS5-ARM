# libc

## remove [CLFLUSHOPT and CLWB]

## remove (`--trace-imports`, `APS5_TRACE_CALLS`) records only the entry of a call

## remove an unlabeled import whose function has no loaded host image

## remove [Linux crash report]

# relinker

## change - `--trace-imports` ([Linux entry stub]

- `--trace-imports` ([Linux entry stub](../../../core/relinker/elfpatcher/src/linux/LinuxElfPatcher.cpp), [macOS entry](../../../core/relinker/elfpatcher/src/macos/MacOsImage.cpp)) leaves every import that is not a PLT slot or a function GOT slot untraced, and the same for a function reached through any other relocation, `sceKernelDlsym`, a weak import, or a module loaded at run time. On Linux the entry stub makes the page of every traced slot readable and writable with `mprotect` before it stores the thunk, so a slot inside `PT_GNU_RELRO` can be replaced; those pages stay writable while tracing is on. On macOS the stub writes the thunk into the bound slot and does not change its protection, because that slot stays in a writable segment. No libc build contains the recorder these stubs call (`TraceImport_nid_no_patch`), so the option has no use until it is removed or an arm64 recorder exists
