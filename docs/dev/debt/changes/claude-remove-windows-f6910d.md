# libc

## remove paths with DOS device names

## remove [Windows main-stack entry]

## remove [Paths below a Windows symbolic link]

## remove `FileIdBothDirectoryInfo`

## remove [RemoveTree]

## remove The Windows libc [exception unwinder]

## remove [Guest file names on Windows]

## remove [Colons in guest names]

## remove [child process registry]

## remove polling `PeekNamedPipe`

## change [Application heap without process parameters]

- [Application heap without process parameters](../../../core/libs/prx/libc/src/ApplicationProcessParameters.cpp) (libc) - an executable relinked from an ELF without a `PT_SCE_PROCPARAM` segment, such as a ps5-payload-dev SDK program, stops with `invalid or missing process parameters`. On the console such a program runs inside its launcher's process, whose parameters and allocator are not modelled

## change [_Thrd_sleep]

- [_Thrd_sleep](../../../core/libs/prx/libc/src/Threads.cpp) (libc, NID `jfRI3snge3o`) follows the Dinkumware threads library shipped with [Visual C++ 2013](https://github.com/adityaramesh/concurrency_runtime/tree/master/VS2013_SP2/crt/src/thr) (`xtime.c`) and C11 Annex K. A PS5 (firmware 11.60, payload process only) read it as an absolute time: values in the past returned 0 at once, `CLOCK_REALTIME` plus 50 ms slept 50 ms. It reads a 16-byte xtime (64-bit seconds and nanoseconds) on the guest `CLOCK_REALTIME`, normalizes the nanoseconds and sleeps through `nanosleep`, retrying on `EINTR`; a null xtime or one whose normalization overflows throws. Guest thread cancellation is not integrated with this wait. The console's `_Thrd_sleep` (disassembled from a title's `libc.prx`) also takes an optional `xtime*` of remaining time and returns `int`; here the sleep is never cut short, so it returns 0 and leaves the remaining time untouched.

## change [Guest arena](../../../core/libs/prx/libc/src/GuestArena.cpp) (libc) - the application map area

- [Guest arena](../../../core/libs/prx/libc/src/GuestArena.cpp) (libc) - the application map area is assumed to end at 0xFC_0000_0000, as `SCE_KERNEL_APP_MAP_AREA_END_ADDR` does on the PS4. The console's low-address layout is not measured. Linux reserves free addresses from 64 KiB, except host mappings and low chunks the Linux address policy refuses; null hints still allocate from 8 GiB. macOS and ASan builds still start the arena at 8 GiB and cannot supply low 32-bit addresses. Guest thread creation ignores a stack address set in its attributes. A host-loaded executable is not moved, so a PIE above the arena gets no memory within 2 GiB of its code ([#5217](https://github.com/boykopovar/AnyPS5/issues/5217))

## change Windows tests cover raw and patched exports

- [_Fetch_{and,or,xor}_seq_cst_{1,2,4}, _Fetch_add_8 and _Fetch_{and,or,xor}_8](../../../core/libs/prx/libc/src/DinkumwareAtomics.cpp) (libc) follow the two-argument unsigned 8-, 16-, 32- and 64-bit helpers in Dinkumware [VC12 xatomic.h](https://github.com/ganboing/crt.vc12/blob/f1d47126bf13d1c9dccaa6c53b72217fd0474968/src/xatomic.h), using sequentially consistent atomic read-modify-write operations and returning the original value. The firmware 3.20 export inventory supplies the names and NIDs; the reference defines inline namespace helpers, so the equivalence to the console exports and their calling convention are inferred, not console-measured. A live, suitably aligned object is required as in the reference; invalid-pointer and misalignment fault behavior on the console is unverified. Host tests cover raw and patched exports, values, neighboring storage and concurrent updates; a finite ordering litmus cannot prove the memory model.

## change [stdc_count_zeros_uc

- [stdc_count_zeros_uc, us, ui, ul and ull](../../../core/libs/prx/libc/src/IntegerBuiltins.cpp) (libc) have not been measured on a console. Their unsigned 8/16/32/64/64-bit arguments and zero-bit counts follow PPSA03671 v01.001.005's bundled libc.prx, read from disassembly and run directly on a Windows host.

## change [stdc_leading_zeros_uc

- [stdc_leading_zeros_uc, us, ui, ul and ull; stdc_trailing_zeros_uc, us, ui, ul and ull](../../../core/libs/prx/libc/src/IntegerBuiltins.cpp) (libc) have not been measured on a console. Their unsigned 8/16/32/64/64-bit arguments, zero-input results and leading/trailing zero counts follow PPSA03671 v01.001.005's bundled libc.prx, read from disassembly and run directly on a Windows host.

## change [stdc_count_ones_uc

- [stdc_count_ones_uc, us, ui, ul and ull](../../../core/libs/prx/libc/src/IntegerBuiltins.cpp) (libc) have not been measured on a console. Their unsigned 8/16/32/64/64-bit arguments and count result follow PPSA03671 v01.001.005's bundled libc.prx, read from disassembly and run directly on a Windows host.

## change [stdc_leading_ones_uc

- [stdc_leading_ones_uc, us, ui, ul and ull; stdc_trailing_ones_uc, us, ui, ul and ull](../../../core/libs/prx/libc/src/IntegerBuiltins.cpp) (libc) have not been measured on a console. Their unsigned 8/16/32/64/64-bit arguments, all-ones results and leading/trailing one counts follow PPSA03671 v01.001.005's bundled libc.prx, read from disassembly and run directly on a Windows host.

## change [_Mtx_timedlock]

- [_Mtx_timedlock](../../../core/libs/prx/libc/src/Threads.cpp) (libc, NID `hPzYSd5Nasc`) follows the console's `libc.prx` at `0x5d50` (PPSA02530): it takes an absolute xtime and returns `_Thrd_timedout` (2) on expiry (`0x8002003c`) or 5 on other failures. The native mutex and condition are `std::timed_mutex` and `std::condition_variable_any`. A thread that already owns a plain mutex waits for the deadline and returns `_Thrd_timedout`, as a PS5 payload process (firmware 11.60) did after 100 ms; the title process is not measured on the console.

## change [modf and modff]

- [modf and modff](../../../core/libs/prx/libc/src/Math.cpp) (libc) - native PS5 execution and unmasked exceptions remain unverified. Linux comparisons with bundled libraries from PPSA03766 and PPSA07923 cover result and integral bits, errno, SSE/x87 flags and control state. Signaling NaNs retain their payload and quiet bit; the measured float path raises SSE invalid while the double path leaves flags unchanged.

## change [Guest time conversions]

- [Guest time conversions](../../../core/libs/prx/libc/src/Time.cpp) rewrite the host process `TZ` when a guest changes its own `TZ`, so other host consumers of that variable (including libSceRtc local time) shift too; code outside libc does not take the zone lock. Zone syntax follows the host C runtime, not FreeBSD; only Linux honours zone file names. If the guest accepts a `TZ` value that the host rejects, conversions throw `std::runtime_error`. A `tm_zone` saved before a `TZ` change can refer to storage now holding the new zone name; `strftime` does not read it.

## change [getc_unlocked, putc_unlocked, getchar_unlocked, putchar_unlocked]

- [getc_unlocked, putc_unlocked, getchar_unlocked, putchar_unlocked](../../../core/libs/prx/libc/src/StandardStreams.cpp) (libc) - byte I/O uses the host unlocked operations; guest EOF/error flags and macro counters follow `FileStream`. Linux status queries use `feof_unlocked`/`ferror_unlocked` because [glibc `feof`](https://github.com/bminor/glibc/blob/d2097651cc57834dbfcaa102ddfacae0d86cfb66/libio/feof.c) and [`ferror`](https://github.com/bminor/glibc/blob/d2097651cc57834dbfcaa102ddfacae0d86cfb66/libio/ferror.c) can acquire the stream lock. Console behavior and other host CRTs remain unverified.

## change [Closed standard descriptors]

- [Closed standard descriptors](../../../core/libs/prx/libc/src/StandardStreams.cpp) (libc) - console startup descriptors remain unmeasured. [Halo: Combat Evolved's PS5 host](https://github.com/thelinkin3000/halo-ce-universal/blob/201e0f18011a30ea6d098ad249bf17eba005d653/port/ps5/host/host_main.c#L407-L429) expects 0 to 2 closed and opens its eboot on them; here it leaves them open. Missing descriptors are opened on `/dev/null`, read-only for 0 and write-only for 1 and 2. Initialization runs before libraries depending on libc; no earlier libc initializer may consume a missing standard descriptor. The `guest_closed_standard_descriptors` test covers startup.

## change [Guest path names](../../../core/libs/prx/libc/src/General.cpp) (libc) are checked

- [Guest path names](../../../core/libs/prx/libc/src/General.cpp) (libc) are checked against FreeBSD 11.4's `NAME_MAX` (255 bytes per component) and `MAXPATHLEN` (1024 bytes with the terminating NUL) before they are resolved, and a longer name fails with `ENAMETOOLONG`, as `namei` does. A backslash counts as a path separator for the component length, because the guest path resolver turns it into `/` before the host call, while FreeBSD treats it as an ordinary name character, so a 301-byte name that contains one is accepted here. `sceNgs2ParseWaveformFile` resolves its path without a try block, so a long component ends in an uncaught `filesystem_error` there where a missing file ended in a `runtime_error` (both end the title). A path through a regular file (`file/x`, `file/`) is not always `ENOTDIR` on the calls that resolve it. None of this was measured on a console.

## change [ftrylockfile]

- [ftrylockfile](../../../core/libs/prx/libc/src/RuntimeSupport.cpp) (libc) - tries the host CRT stream lock that `flockfile`, `funlockfile` and each locking host stdio call on the stream take, so it returns -1 while another thread holds the stream through `flockfile` or is inside such a call, and 0 when it acquires the lock or already owns it (recursively, released by as many `funlockfile` calls), as FreeBSD 11 [`_ftrylockfile`](https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/lib/libc/stdio/_flock_stub.c#L89-L104) does. A libc export holds the lock only for each host call it makes, not across several host calls or while it updates the guest `FILE` prefix. Linux uses glibc `ftrylockfile`. A null or closed stream throws where FreeBSD dereferences it

## change [realpath]

- [realpath](../../../core/libs/prx/libc/src/RealPath.cpp) (libc) follows FreeBSD 11's [`realpath.c`](https://github.com/freebsd/freebsd-src/blob/stable/11/lib/libc/stdlib/realpath.c) with two gaps. A host symbolic link with a relative target under the guest root is expanded as `realpath1` does (a dangling link fails with `ENOENT`, more than 32 links with `ELOOP`), but a link with an absolute target is not expanded, nor is anything below it, because the target is a host path with no guest path to map to. Expansion works on the guest path, so a host link whose text climbs above a path alias root is resolved against the guest tree, not the host one. Otherwise `..` drops the previous component lexically, as `Resolve` does for every guest path.

## change [asinl]

- [asinl](../../../core/libs/prx/libc/src/Math.cpp) (libc) follows the `asinl` of the `libc.prx` bundled with PPSA28319 (disassembly), FreeBSD msun's [`e_asinl.c`](https://github.com/freebsd/freebsd-src/blob/9f0432041b8fb69832f10c32da50a67f34feeb61/lib/msun/src/e_asinl.c) with the ld80 [`invtrig.c`](https://github.com/freebsd/freebsd-src/blob/9f0432041b8fb69832f10c32da50a67f34feeb61/lib/msun/ld80/invtrig.c) coefficients, which the binary holds as the same 80-bit constants. For |x| > 1, the infinities and NaN, Sony's error helper raises `FE_INVALID` and sets `errno` to `EDOM` before returning `(x - x) / (x - x)`, so a NaN argument also sets `EDOM`; msun itself sets no `errno`. 20 million random arguments in (-1, 1) give the same bits as that code run on a Windows host. The system `libSceLibcInternal` that RetroArch (PPSA99169) imports is assumed to have the same code

## change since `FlushFileBuffers` needs a writable handle

- [sceKernelSync](../../../core/libs/prx/libc/src/General.cpp) (libkernel) on Linux skips a recorded file it cannot open for reading. Such a file's data may not reach the disk before a host crash; the guest reads the same data either way

## change [Writes on an update stream]

- [Writes on an update stream](../../../core/libs/prx/libc/include/FileStream.hpp) (libc) directly after a read differ from the console in where they land. Linux glibc writes at the stream position: after `fgetc` on an `r+` stream over `0123456789`, `fputs("XY")` gives `0XY3456789` where FreeBSD gives `0123456789XY`; matching FreeBSD there needs the stream to track whether it was positioned since its last read. Reads directly after writes follow FreeBSD's `__srefill`

## change [setvbuf and setbuf](../../../core/libs/prx/libc/src/StandardStreams.cpp) (libc) on Windows

- [setvbuf and setbuf](../../../core/libs/prx/libc/src/StandardStreams.cpp) (libc) hand the guest's buffer to the host library on Linux and macOS; macOS's write watch protects watched pages, so a refill into one is expected to fail there (not tested)

## change [CLFLUSHOPT and CLWB]

- [CLFLUSHOPT and CLWB](../../../core/libs/prx/libc/include/CacheFlushEmulation.hpp) (libc) on an x86-64 host without them (Intel before Skylake, and CLWB before Ice Lake on desktop parts) are run as CLFLUSH on the same operand on Linux by [an emulation](../../../core/libs/prx/libc/src/specifics/linux/CacheFlushEmulation.cpp) that libc's fatal signal report asks before it reports a SIGILL and that libkernel's guest fault delivery also consults first (#127). Each execution costs a host fault, so a loop that flushes a large buffer this way is far slower than on the console; a relink with `--to-intel` rewrites CLFLUSHOPT ahead of time but leaves CLWB, which Intel hosts from Ice Lake on run natively. FS- and GS-relative forms are declined and still end the process. The decoding and the stepped-over lengths are covered by host tests; no run on a Haswell or Broadwell host has confirmed a title gets past its first flush. CLFLUSH evicts a line that CLWB may keep, which only costs a later miss.

## change [printf family conversions]

- [printf family conversions](../../../core/libs/prx/libc/include/WindowsFormatting.hpp) (libc) - a format with an unknown conversion or a `%n` goes to `FormatWindows`, which follows the title `libc.prx` `_Printf` measured from PPSA13934, PPSA07923, PPSA05916 and PPSA04158: `%q`, `%D`, `%O` and `%U` are unknown conversions; an unknown character is printed with its leading `%`, and width, `-` and discarded length modifiers behave as measured (`%5y` is `   %y`, `%hhz` is `%z`). `%%` takes a width. A trailing `%` reads past the format's NUL and is not reproduced; it throws. `#`, precision and a `0` without a width are ignored, as a payload process on a PS5 (firmware 13.60) printed `%#k` and `%.2k` as `%k`; `+`, space and `0` are ignored on an unknown conversion and a width pads it with spaces, in the `_s` forms too, and `'` is itself an unknown conversion (`%'d` prints `%'d`), as the `libc.prx` of PPSA07923 and PPSA13934 does

## change [The scanf family](../../../core/libs/prx/libc/src/Formatting.cpp) (libc) - a `q` length

- [The scanf family](../../../core/libs/prx/libc/src/Formatting.cpp) (libc) - a `q` length is not measured on a console for `vsscanf`, `scanf`, `vscanf` or the `_s` forms. `fscanf` and `vfscanf` end the scan at it on every host, with nothing stored, as they did on a PS5 payload process (firmware 11.60, 2026-11-08) for `%qd` and `%qx`; `%qi`, `%qu`, `%qo` and `%qX` and the stream position after the scan are not measured. `scanf` and `vscanf` follow them. The `_s` forms take `q` as the conversion and pass `%q` to the host libc. `sscanf` ends the scan at the `q` directive with nothing stored on every host, as it does on a PS5 (firmware 12.70) for `%qd`, `%qS` and `%qC`, and `vsscanf` follows it.

## change [Guest path resolution]

- [Guest path resolution](../../../core/libs/prx/libc/src/General.cpp) falls back to ASCII case-insensitive component lookup, following [shadPS4's host filesystem](https://github.com/shadps4-emu/shadPS4/blob/945dbc3cc3eee80ac3e053b438502ed936fa6bb2/src/core/file_sys/backends/host_fs.cpp). PPSA03747 requests `Skyrim.INI`, `Data/Video` and lowercase archive/plugin names that differ from the dump's filenames. Exact host names take precedence; multiple fallback matches throw instead of selecting an arbitrary file. Existing parent names are resolved when creating a new file, and guest mount aliases use the same ASCII comparison. Results are not cached, so renames and newly created files remain visible. Unicode case folding and PS5 behaviour for case-colliding host entries are unverified; host roots are used as supplied. A relinked module's `<name>.guest.prx` is matched the same way when the original module is not beside it: Borderlands 4 (PPSA01494) loads `/app0/prx/libRenoirCore.PS5.prx`, which it ships as `librenoircore.ps5.prx`. A relinked module request that misses both the exact and the case-insensitive `<name>.guest.prx` takes the sibling whose stem (the name without its last extension, ASCII case ignored) equals the requested stem and that ends with `.guest.prx`, shortest name first: Unity IL2CPP titles load `Media/Modules/<name>.prx` and `Media/Plugins/<name>.prx`, and the relinker names the converted module after the ELF it was built from, `<name>.elf.guest.prx`. The console's module namespace is assumed to ignore case and the extension; several stem matches pick the shortest name instead of throwing, which is not measured on a console

## change [tzname]

- [tzname](../../../core/libs/prx/libc/src/Time.cpp) (libc) points at the host's zone names, read at load and again by `tzset`; the abbreviations a `TZ` string gives (`EST5EDT` is `EST` and `EDT`) stay unchanged. A payload process on a PS5 (firmware 13.60) read both names empty with `TZ` unset, and its `%Z` printed nothing whatever `tm_zone` held; the names a title process sees are not known

## change [localtime, mktime]

- [localtime, mktime](../../../core/libs/prx/libc/src/Time.cpp) (libc) - on macOS `mktime` converts through the host's `mktime`, which refuses every year before 1900. A local time before 1900 is instead solved for directly: the offset `localtime_r` gives for a candidate time, which follows the zone's history (local mean time before its first transition), is subtracted from the local fields, and the step is repeated until the offset holds. `tm_isdst` is not consulted there, so a time with `tm_isdst` set where the zone had no daylight offset is taken as standard time. FreeBSD's [`time1`](https://github.com/freebsd/freebsd-src/blob/stable/11/contrib/tzcode/stdtime/localtime.c#L2036) would instead shift it by the difference between one of the zone's daylight types and a standard one. `gmtime` converts every time whose year fits an `int` on Linux and macOS.

## change [Run report]

- [Run report](../../../core/libs/prx/libc/src/RunReport.cpp) (libc) - the report is written when the run ends through exit or _exit, and on Linux and macOS when the entry returns (an atexit hook). A run that ends in std::terminate (an exception nothing caught, such as a function that is not implemented) writes it with exit `abort` and reason `runtime-stop` before the terminate handler runs; a run that crashes on a signal, calls abort itself or is killed writes no report. The child-process tests that cover the terminate path are built on Linux and macOS only. The macOS code has not been run. `--aps5-report` stays in the guest's argv.

## change [Need_sceLibc

- [Need_sceLibc, _thread_autoinit_dummy_decl and _thread_autoinit_dummy_decl_stub](../../../core/libs/prx/libc/src/StandardStreams.cpp) (libc, NIDs `P330P3dFF68`, `kQelMBYgkK0`, `dmUgzUX3nXU`) are exported by the `libc.prx` of PPSA01341 v01.007.000 at `0x15d780` and `0x1a60a8`; this libc holds 1 and 0, 0. The console's values are unmeasured: no code path in that module reveals what they hold, so a title reading another value would differ. The two declarations share one address there and alias; here the stub is an assembler alias of the first, so both names resolve to one object on GNU, Clang and Apple targets, and stay separate objects only on Emscripten. Nothing in this tree reads them and no dump imported them.

# libkernel

## change [sceKernelGetSocPowerConsumption]

- [sceKernelGetSocPowerConsumption](../../../core/libs/prx/libkernel/System/src/ThermalSensors.cpp) (libkernel) - returns `EINVAL` and writes nothing (a null buffer returns `EFAULT`, where the console faults), as `sceKernelGetSocSensorTemperature` does when the host has no sensor: the host's package power is not read (Linux RAPL `energy_uj` is readable by root only). The prototype is not documented. PS5LM Plus (PPSA99581) passes a zeroed 128-byte buffer and, on success, reads its first 32-bit word as milliwatts, accepting 1000 to 350000; on failure it shows 0 W. On PS5 firmware 13.60 a payload process gets 0 and 112 bytes (28 32-bit words) written, the first one about 4700 when idle, and a null buffer faults; the unit is not known

## change [Trailing-slash file creation]

- [Trailing-slash file creation](../../../core/libs/prx/libkernel/File/src/Open.cpp) (libkernel) - lookup and native open are separate host operations, so concurrent path changes can alter the reported error. For `O_CREAT` with a trailing separator, Linux and macOS correct a host `EISDIR` or `EINVAL` from a metadata lookup after the open. [FreeBSD 11.4](https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/sys/kern/vfs_lookup.c#L947-L951) rejects a missing final component with `ENOENT`. Not measured on a PS5.

## change [getlogin_r]

- [getlogin_r](../../../core/libs/prx/libkernel/System/src/Login.cpp) (libkernel) returns the host effective account name from `getpwuid_r(geteuid())`. A valid account returns a name even without a login session; host `getlogin_r`, `USER` and `LOGNAME` are not consulted. The console's login name and behaviour without a session are unknown. Account lookup or encoding failures, a missing or empty account name, and account records exceeding the 16 KiB lookup buffer throw; there is no replacement name or retry. A short guest buffer returns `ERANGE` without modifying it, and a null output returns `EFAULT`. An unwritable output buffer returns `EFAULT` as this implementation's host fallback; console fault behaviour is unmeasured.

## change [sceKernelConvertUtcToLocaltime, sceKernelConvertLocaltimeToUtc](

- [sceKernelConvertUtcToLocaltime, sceKernelConvertLocaltimeToUtc](../../../core/libs/prx/libkernel/Time/Time.cpp) (libkernel) convert with the host time zone at the given instant, as libc `localtime` does, instead of the console's time zone setting. `west_sec` holds the standard-time offset in seconds east of UTC, despite its name, and `dst_sec` the daylight saving seconds in effect. This follows PPSA99203 ([PS5SX2](https://github.com/Swordpdf/PS5SX2/blob/b4cf55e87c34e8a2a1cd9302df4373e5a94d28f4/ps5/frontend/fe_ps5.cpp#L54-L63)), whose author saw a console write 7200 and 3600 into the 16-byte block; which zone that console was set to is not recorded, so whether `west_sec` includes daylight saving is not settled. [shadPS4](https://github.com/shadps4-emu/shadPS4/blob/23c41333/src/core/libraries/kernel/time.cpp) also stores seconds east. PPSA99203 declares the last argument of `sceKernelConvertUtcToLocaltime` as `uint64_t*`; 32 bits are written. In a repeated or skipped local hour, `sceKernelConvertLocaltimeToUtc` takes the offset in effect one standard offset earlier. Its last argument receives the zone's daylight saving amount whether or not it is in effect, found by sampling the host zone over the year around the result, while `dst_sec` is the amount in effect: the libc `mktime` that PPSA99109 bundles (text 0x70ebb-0x70ee5) subtracts that amount when `tm_isdst` is set outside summer time. That `mktime` passes `tm_isdst` as the second argument, which is ignored, so it does not choose the offset in a repeated hour. The `gettimeofday` time zone still reports no offset and no daylight saving. An instant the host cannot convert is moved a whole number of 400-year Gregorian cycles; the console's result there is unmeasured. A non-null output pointer that is unwritable returns `SCE_KERNEL_ERROR_EFAULT` (`0x8002000e`) as a host-safety fallback, where a PS5 (13.60) faulted with `SIGSEGV`. The outputs are written in order (the converted time, then the zone state, then the daylight saving seconds), so a fault on a later pointer leaves the earlier ones already written; the console's order is unmeasured.

## change [sceKernelConvertUtcToLocaltime and sceKernelConvertLocaltimeToUtc, measured]

- [sceKernelConvertUtcToLocaltime and sceKernelConvertLocaltimeToUtc, measured](../../../core/libs/prx/libkernel/Time/Time.cpp) (libkernel) - a payload process on a PS5 (firmware 13.60) set to UTC-3 with Brazil's history differs from AnyPS5 in two ways. The 16-byte block's first 8 bytes hold the zone's last transition at or before the instant (`1550368800`, the end of summer time in February 2019, for every 2026 and 2038 date; `-57967200` for 1970), not the instant. The last argument is 3600 in every case but `sceKernelConvertLocaltimeToUtc` at 1970-01-01 (0), even in 2026, when the zone has had no summer time since 2019. The offsets, `dst_sec` and the converted times match the zone's history, and both calls return 0 with null outputs

## change [AMM PRT ranges]

- [AMM PRT ranges](../../../core/libs/prx/libkernel/Apr/src/Apr.cpp) (libSceAmpr) - effects inferred from the names, not confirmed on a title; checks and their order from ampr_emu, where `MapAsPrt` is a map with the PRT flag and protection 0 and `AllocatePaForPrt` a type and protection change with mask 1019, both checking the buffer memory after its size. Unbacked pages read as zeros with GPU read access, so GPU writes fault. `AllocatePaForPrt` backs pages from the pool; `RemapIntoPrt` moves a mapped range in and ignores its opcode; `UnmapToPrt` returns pages to the pool. A plain map, unmap or remap ends a PRT range; PRT commands outside one throw

## remove on Windows the `.ehmeta` tables and the image file name are cached

## change flags 1 finds any module and flags 2 refuses the system ones

- [sceKernelGetModuleInfoFromAddr](../../../core/libs/prx/libkernel/Module/src/ModuleInfo.cpp) (libkernel) - as in a payload process on a PS5 (firmware 13.60), flags 1 finds any module and flags 2 refuses the system ones (`ESRCH`), here the host libraries; other flags clear the 0x1A8 bytes and return `EINVAL`, any failure clears them, `st_size` is left 0, and a null info returns `EFAULT` (with other flags the console faulted; here it throws). Flags 2 finding a title module was not measured. The layout follows [shadPS4](https://github.com/shadps4-emu/shadPS4). The id is the loader handle or a stable id from that range, and the name is the host file name without `.guest.prx`, where the console keeps `.sprx`. Only the first 4 load segments are reported. `tls_offset` is 0 and `ref_count` 1 (the console gave 5 for system modules)

## change [sceKernelGetModuleInfo](

- [sceKernelGetModuleInfo](../../../core/libs/prx/libkernel/Module/src/ModuleInfo.cpp) (libkernel) - the 0x160-byte layout (`st_size`, `name[256]`, 4 segments, `segment_count`, `fingerprint[20]`) follows [fpPS4](https://github.com/red-prig/fpPS4/blob/04cefd43e6fddd1ab033e7980cd356d14c964905/sys/sys_types.pas#L319-L337) and [shadPS4](https://github.com/shadps4-emu/shadPS4/blob/0fe263a4760dfbfa973366890061749b4af0de97/src/core/module.h#L15-L31). Only that `st_size` is accepted, as in shadPS4; other sizes return `EINVAL`, a null pointer `EFAULT` and a handle `sceKernelGetModuleList` does not list `ESRCH`. Name and segments are the ones `sceKernelGetModuleInfoFromAddr` reports, so `prot` uses the read/write/execute bits 1/2/4, while fpPS4 and shadPS4 store the ELF `p_flags`. The fingerprint is left zero, as the host image does not carry it

## change [sceKernelAvailableFlexibleMemorySize]

- [sceKernelAvailableFlexibleMemorySize](../../../core/libs/prx/libkernel/DirectMemory/Export.cpp) (libkernel) - the segments of the title's executable and of its `.guest.prx` modules count against the configured flexible-memory budget (448 MiB by default) while loaded, for this size and for flexible maps. A title may declare a larger budget through `kernel.flexibleMemorySize` in `param.json`; by default this does not reduce the 13.5 GiB direct-memory size, and with `APS5_DIRECT_MEMORY_FROM_FLEXIBLE` it does (see `sceKernelGetDirectMemorySize`). Rejection of zero or a value not aligned to 16 KiB has not been measured on a console. This segment-accounting model follows [shadPS4](https://github.com/shadps4-emu/shadPS4/blob/3a9f57265d28975658f1ca941daa5c879c7a74bd/src/core/module.cpp#L165), which maps every segment of a module outside its system module directory as flexible memory on the PS4. [Counted](../../../core/libs/prx/libkernel/Module/src/ModuleInfo.cpp) are the segments the title's ELF gives permissions, each rounded to 16 KiB pages; not counted are segments without permissions, the relinker's own blocks (on Linux both are the read/write/execute `PT_LOAD`s, plus the header block at file offset 0) and the host system libraries. The Linux image carries no marker for the relinker's blocks, so they are told apart by those flags and that offset only: a title segment that is writable and executable, or starts at file offset 0, is not counted. A module whose segments exceed what is left still loads, and the available size then reads 0; shadPS4 fails the segment map instead ([memory.cpp](https://github.com/shadps4-emu/shadPS4/blob/3a9f57265d28975658f1ca941daa5c879c7a74bd/src/core/memory.cpp#L519-L524) returns `EINVAL`, [module.cpp](https://github.com/shadps4-emu/shadPS4/blob/3a9f57265d28975658f1ca941daa5c879c7a74bd/src/core/module.cpp#L168-L169) asserts). Which segments the PS5 charges, its rounding, whether system modules use the title's budget and when an unload releases the charge are not measured. PPSA15508 subtracts the reported size and a 10 MiB module allowance from its own 448 MiB budget at start-up and stops when the result exceeds its 146 MiB code and data limit ([#2883](https://github.com/boykopovar/AnyPS5/issues/2883))

## change [Protecting a host thread's stack]

- [Protecting a host thread's stack](../../../core/libs/prx/libkernel/DirectMemory/DirectMemory.cpp) (libkernel) - on Linux the reported range of the main thread is mostly unmapped; the unmapped pages from the bottom of a protect up to the top of the stack are mapped read/write in place, then the protect is applied, so the stack never has to grow down to the protected pages, which Linux refuses within its stack guard gap (1 MiB by default) above a readable mapping. The pages below a protect stay unmapped and out of the stack's reach, where on the console the stack goes on below them

## remove [Foreign guest module image protection on Windows]

## change [Fixed reservations outside the guest arena]

- [Fixed reservations outside the guest arena](../../../core/libs/prx/libkernel/DirectMemory/DirectMemory.cpp) (libkernel) - `sceKernelReserveVirtualRange` with `MAP_FIXED` fails with `SCE_KERNEL_ERROR_EINVAL` when outside the guest arena (below 0x10000 on Linux, below 0x200000000 on macOS), and with `SCE_KERNEL_ERROR_ENOMEM` on a no-overwrite conflict or an occupied arena range (such as host regions), following FreeBSD 11.4 [vm_map_find](https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/sys/vm/vm_map.c#L1566) (where `KERN_NO_SPACE` maps to `ENOMEM`). The console places fixed ranges below 0x200000000: PS5X360 (PPSA50011), a Xenia port measured on firmware 13.60, reserves fixed ranges below 4 GiB and puts its code cache at 0x40000000 and 0x50000000. Here the title gets the error, falls back where it can, and stops with its own message when its code cache can't be placed (#10143).

## change Dungeons (PPSA16064) selects on descriptor 0

- [select](../../../core/libs/prx/libkernel/Socket/src/Socket.cpp) (libkernel) - console standard-stream behavior is unverified. Regular files, directories and archived files at descriptors 0 to 2 use vnode readiness, including host redirection (`< file`, `> log.txt` or `2> log.txt`): they are readable and writable even at EOF. Other standard descriptors reaching the fallback use the console model: descriptor 0 is never reported readable and descriptors 1 and 2 are writable; reads from descriptor 0 still go to host stdin. `/dev/random` and `/dev/urandom` follow `randomdev_poll` for a seeded device under [`selscan`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/sys_generic.c#L1178-L1236), which asks once with the flags of every set the descriptor is in: in the read set they are readable and reported in no other set, and otherwise they are reported in the write and exception sets they were asked in. A regular file, a directory or a file read from app0.zar is always readable and writable and never in the exception set, as `vop_stdpoll` answers, on every host. Guest sockets and libSceNet sockets are polled. A kqueue is readable while one of its events is triggered and is never writable or in the exception set, as FreeBSD 11.4's [`kqueue_poll`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/kern_event.c#L1900-L1924) answers, on every host. Other descriptors are polled through the host. Dungeons (PPSA16064) selects on descriptor 0, and RetroArch (PPSA99169) selects on its web server's wake-up pipe next to its listening socket

## remove [ReadStorageTemperature]

## remove [NativeMetadataPath, OpenNative, sceKernelUnlink, OpenPlaceholder]

## change [Guest main stack]

- [Guest main stack](../../../core/libs/prx/libkernel/Pthread/src/Thread.cpp) (libkernel) - on Linux the title's entry point runs on a stack that ends at the address a payload's main thread stack ends at on a PS5 (firmware 13.60), `0x7eeffc000` (moved with the guest arena in ASan builds), with a 16 KiB guard below it. Its size is the host's `RLIMIT_STACK` (8 MiB when unlimited), not the console's: the `sceUserMainThreadStackSize` of the title's process parameters is not read, and the payload's stack was 2 MiB. A guest mapping already registered in that range stops the entry with an error that names the range instead of being replaced. macOS still enters the title on the host stack

## remove [scePthreadYield](

## change [sceKernelGetTscFrequency]

- [sceKernelGetTscFrequency](../../../core/libs/prx/libkernel/Time/Time.cpp) (libkernel) pins its thread to the CPU it runs on for the 20 ms measurement, so that both TSC reads come from one counter. If the pin can't be set (`sched_getcpu` or `pthread_getaffinity_np` fails on Linux), the measurement runs unpinned. On a host whose CPU TSCs differ, the result can then be wrong as before. Neither call is known to fail for the calling thread's own CPU, which is always in its allowed set. macOS never pins.

## change [Linux runtime module initialization]

- [Linux runtime module initialization](../../../core/libs/prx/libkernel/Module/src/DynamicLoader.cpp) (libkernel) - modules in explicit runtime directories can be mapped for bindings before an explicit guest load runs their entry and init array once with the caller arguments. Finalizers run only after initialization completed. Console dependency-start and finalization ordering are unmeasured. macOS uses its existing lifecycle path.

## change [sceKernelMprotect, sceKernelMtypeprotect]

- [sceKernelMprotect, sceKernelMtypeprotect](../../../core/libs/prx/libkernel/DirectMemory/DirectMemory.cpp) (libkernel) - on a PS5 (firmware 13.60) both, and `mprotect`, change the mapped parts of a range, skip its gaps and return 0, also when the range starts in a gap or is wholly unmapped, as here. On the console `sceKernelMtypeprotect` over a range with any flexible page returns `0x8002002d` and changes nothing; here it changes the pages and returns 0, since flexible memory mapped through `mmap` is not tracked. The batch map and memory pool protect operations still return `EINVAL` for an unmapped start, which was not measured. Every part is checked for a GPU or image pin before the first is protected; a host failure in a later part leaves the earlier parts changed. On Linux a range over the host-only pages around a guest thread's stack still fails with `EACCES`.

## change [JIT shared memory]

- [JIT shared memory](../../../core/libs/prx/libkernel/DirectMemory/Jit.cpp) (libkernel) - `sceKernelJitCreateSharedMemory`, `sceKernelJitCreateAliasOfSharedMemory` and `sceKernelJitMapSharedMemory` take the signatures of [Orbital](https://github.com/AlexAltea/orbital)'s `tools/ida/db_types.json` (name, length, maximum protection, descriptor out; descriptor, maximum protection, descriptor out; descriptor, protection, address in and out), which ps4sdk, ps5-jar-loader and the call sites in RetroArch PPSA99169, XPSemu PPSA97358 and VLC PPSA85300 match; SharpProspero declares the alias as returning the descriptor. The object is a host anonymous file shared by its descriptors (a `memfd` on Linux), the alias is a duplicate descriptor, and every map maps the whole object, so writes through one view show through the others; a non-null address is a hint, as in `mmap` without `MAP_FIXED`. Not measured on the console: a length that is zero or not a multiple of 16 KiB and protection bits other than CPU read, write and execute are `EINVAL`; an alias or a map asking for more than the descriptor's maximum protection (write and execute counting as read) is `EACCES`, as FreeBSD 11's `vm_map_protect` treats a protection past `max_protection`; a descriptor that is not a JIT object is `EBADF`. The name is ignored, the objects do not count against the flexible memory budget, `mprotect` of a view is not limited to the maximum protection, and `mmap` of the descriptors maps the object as a [regular file](../../../core/libs/prx/libkernel/DirectMemory/PosixMemory.cpp), so its views and the JIT views see each other's writes. On Linux the `memfd` is created without `MFD_EXEC`, which Linux 6.3 added and older kernels reject with `EINVAL`, and relies on the protection of the mapping: the flag only sets the file's execute permission bits, and the direct memory `memfd` is mapped executable the same way; a host with `vm.memfd_noexec` set to 2 refuses the creation and the call throws

## change [EVFILT_VNODE on macOS]

- [EVFILT_VNODE on macOS](../../../core/libs/prx/libkernel/Equeue/src/FileEvent.cpp) (libkernel) registers `EVFILT_VNODE` on a duplicate of the descriptor in a host kqueue, whose notes have FreeBSD's values, and drops the `NOTE_LINK` that XNU adds to `NOTE_DELETE` when the watched file or directory is removed, since FreeBSD's `vop_remove_post` and `vop_rmdir_post` report `NOTE_DELETE` alone. A directory registered with `NOTE_EXTEND` is accepted but never receives it: XNU reports a move between directories as `NOTE_WRITE` alone, with `NOTE_LINK` for a subdirectory

## remove [Windows file identity]

## change [Directory st_blksize]

- [Directory st_blksize](../../../core/libs/prx/libkernel/File/src/NativeStat.cpp) (libkernel) - `stat` and `fstat` report `st_blksize` 0x10000 for every directory, app0.zar directories included, as a PS4 Pro (firmware 10.71) reports for `/app0`, `/app0/sce_sys` and the system library directory. Titles size one `getdents` buffer from it: CUSA18659 reads `st_blksize` + 264 bytes once. The console reports 0x8000 for `/data` directories, which are not told apart here, and files keep the host's value where `/app0` files report 0x10000

## remove [lstat of a Windows reparse point that is not a link]

## change [Windows directory descriptors]

- [Directory descriptors](../../../core/libs/prx/libkernel/File/src/DirectoryDescriptor.cpp) (libkernel) take one snapshot of the directory, on the first `getdents`, `getdirentries` or non-zero `lseek` (`SEEK_SET` or `SEEK_CUR`), and keep it until it is discarded; `lseek` to offset 0 only discards the snapshot, and the next read lists the directory again, so every rewind costs O(entries) on the next read. `lseek` takes the offset as an entry index and `SEEK_CUR` with offset 0 only reports the index. `SEEK_END` throws because FreeBSD defines it relative to the directory size, which is not modelled. A negative result returns `EINVAL` and a `SEEK_CUR` offset that overflows returns `EOVERFLOW`, as FreeBSD `vn_seek` reports them. Names whose UTF-8 encoding exceeds the one-byte `d_namlen` limit are not representable in this guest directory-record layout, so `getdents` and `getdirentries` throw when they reach one; FreeBSD's behavior for host filenames that exceed its `MAXNAMLEN` is not verified. `getdirentries` reports through `basep` the entry index its block starts at, so only 0 and the values from `basep` or `lseek` are valid offsets; FreeBSD offsets are filesystem cookies. Descriptors retain the opened directory's native handle across renames. Enumeration reloads and `*at` operations resolve its current path, so a concurrent rename between resolution and the operation is not atomic. Enumeration of a removed directory and network-share path queries have not been verified

## remove [ftruncate, truncate, sceKernelFtruncate]

## remove [Windows directory entry types]

## change [/dev/random and /dev/urandom]

- [/dev/random and /dev/urandom](../../../core/libs/prx/libkernel/File/src/RandomDevice.cpp) (libkernel) opened for reading return a descriptor backed by the host null device whose reads are filled with host OS entropy (`getentropy`); both paths behave the same, never block, and positioned reads ignore the offset (FreeBSD `random(4)`). Only the exact paths are recognised, `fstat`, `lseek` and `mmap` see the null device, and opening them for writing throws

## change [/dev/null]

- [/dev/null](../../../core/libs/prx/libkernel/File/src/RandomDevice.cpp) (libkernel) opened with `sceKernelOpen` returns a descriptor on the host null device, in any access mode. A payload process on a PS5 (firmware 11.60) opened it read-write, and `sceKernelPread` returned 0 and `sceKernelPwrite` the length (run `2026-11-12T185520Z_F_libkernel_pread_nonfile`); other access modes, other calls on the descriptor and a duplicate of it were not measured. PPSA24423 opens it read-only, which was not measured

## change [Guest thread x87 control word]

- [Guest thread x87 control word](../../../core/libs/prx/libkernel/Pthread/src/Thread.cpp) (libkernel) - not measured on a console, and the initial thread keeps the control word the host starts it with: a new guest thread starts with `0x037f` (64-bit precision, every exception masked) whatever its creator uses. That is FreeBSD 11's start state, whose [`cpu_copy_thread`](https://github.com/freebsd/freebsd-src/blob/release/11.0.0/sys/amd64/amd64/vm_machdep.c#L428-L446) leaves a new thread's FPU state uninitialized so that its first FPU instruction loads `fpu_initialstate` (`__INITIAL_FPUCW__`), and the control word of the libSceFiber option that starts fibers with the default FPU state

## change [Shared memory]

- [Shared memory](../../../core/libs/prx/libkernel/File/src/SharedMemory.cpp) (libkernel) on Linux implements anonymous and named objects, bounded descriptor writes and seeks, and `shm_unlink` with effective read/write permission checks from FreeBSD 11. Named paths up to 1023 bytes use `/anyps5-shm-` plus SHA-1; collisions are not detected, and the namespace is shared across processes in the host mount namespace. Named creation applies the guest umask without changing the host mask. Linux procfs and `/dev/shm` are required. Operations use an advisory directory lock; external host operations bypass it, unrelated objects serialize, and descriptor operations require two spare host descriptors and compare device/inode with the initial descriptor identity on both the pinned-object and ordinary-file fallback paths. [Guest mappings](../../../core/libs/prx/libkernel/DirectMemory/PosixMemory.cpp) support shared and private mappings of these descriptors through the allocation tracker and pin a duplicate descriptor during validation and mapping; mapping requires one spare host descriptor; file-backed mappings use the write-watch scan fallback because aliases and descriptor writes bypass per-mapping tracking. Invalid non-null name pointers, console behaviour and title compatibility remain unverified.

## change Windows has no query for that space and macOS is not wired up

- [sceKernelAddReadEvent and sceKernelAddWriteEvent](../../../core/libs/prx/libkernel/Equeue/Equeue.cpp) (libkernel): a read event on a listening socket, here and in `kevent`, reports the number of completed connections waiting to be accepted in `data`, as FreeBSD 11.4's [`filt_solisten`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/uipc_socket.c#L3384-L3392) reports `so_qlen`: on Linux a TCP listener's accept queue from `TCP_INFO` (`tcpi_unacked`, which Linux fills with the accept backlog for a listening socket), and elsewhere, or for a listener that is not TCP, 1 while a connection is waiting, as no host call reports that count. A write event reports the free space of the socket's send buffer in `data`, as FreeBSD 11.4's [`filt_sowrite`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/uipc_socket.c#L3358-L3382) reports `sbspace`: on Linux the host's `SO_SNDBUF` less the bytes `SIOCOUTQ` counts as queued, which include the host's per-packet overhead, so the space shrinks by somewhat more than the bytes sent. macOS is not wired up, so it reports the whole `SO_SNDBUF`, which does not shrink as data is queued. A size above 1 is a stream socket's low watermark, replaced when the event is added again; other sockets and sizes above `INT64_MAX` throw

## remove [Datagram read events on Windows]

## remove [sceKernelPread, sceKernelPwrite, sceKernelPreadv, sceKernelPwritev]

## remove [sceKernelAioSubmitReadCommands, sceKernelAioSubmitWriteCommands and their Multiple variants]

## change [The sandbox CA list]

- [The sandbox CA list](../../../core/libs/prx/libkernel/File/src/SandboxCertificates.cpp) (libkernel), `/<sandbox word>/common/cert/CA_LIST.cer`, `/system/common/cert/CA_LIST.cer` and `/common/cert/CA_LIST.cer`, is a PEM bundle of the host's trust anchors, written once per process to `cert_cache/CA_LIST.cer` in the run directory with the owner write bit cleared: `SSL_CERT_FILE` or the first of `/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt`, `/etc/ssl/ca-bundle.pem` and `/etc/ssl/cert.pem` that exists. On macOS, `/etc/ssl/cert.pem` is a static snapshot and does not reflect roots added to or distrusted in the Keychain. Existing guest files, explicit aliases and blocked mounts take precedence over the provider. Without any certificate the path does not exist. Whether the console serves a file at `/system/common/cert/CA_LIST.cer` or `/common/cert/CA_LIST.cer` is unverified: the only evidence for the two is that PPSA99058 opens them for its certificate store and networking works once they resolve, which shows a call site and not a console listing, so a title that tries several locations may take a branch here that it never takes on the console (`/system/common/` is at least a prefix `sceKernelLoadStartModule` already maps, for `/system/common/lib/`; nothing shows that a sandboxed process can open `/common/cert/` at the sandbox root). The console file's format is unverified: only that bundled OpenSSL accepts a PEM bundle there is shown (ProsperoRadio PPSA99001 and SwanStation PPSA98510, #5001). The other entries of the console's `common/cert` directory, the directory itself (it does not exist here) and the error a write open gets (`EACCES` from the host here) are unverified

## remove [setcontext](

## change [scePthreadAttrGet, pthread_attr_get_np and sceKernelIsStack]

- [scePthreadAttrGet, pthread_attr_get_np and sceKernelIsStack](../../../core/libs/prx/libkernel/Pthread/src/Thread.cpp) (libkernel) report the stack of a host thread the library did not create, on Linux, as its host stack from the first 16 KiB boundary up

## change delivers a page fault on a mapped page with the wrong protection

- [sceKernelInstallExceptionHandler](../../../core/libs/prx/libkernel/System/src/Exception.cpp) (libkernel) delivers a page fault on a mapped page with the wrong protection as SIGSEGV (`mc_trapno` 12), FreeBSD's choice under the default `machdep.prot_fault_translation`; [fpPS4](https://github.com/red-prig/fpPS4/blob/036a611bef2ca35da838c4d57d8502907ed5e4a1/sys/kern/trap.pas#L630-L667) delivers SIGBUS there, and the console's choice is not verified. The other traps follow FreeBSD 11's amd64 [`trap()`](https://github.com/freebsd/freebsd-src/blob/stable/11/sys/amd64/amd64/trap.c). Only faults in title code are delivered: the guest arena, on Linux the executable and `.guest.prx` modules. Unity's PS5Util module installs a SIGUSR1 handler that reads `uc_mcontext.mc_rsp` (offset 0xf8 of the context) and raises SIGUSR1 on other threads to stop them for garbage collection

## change leaves faults in the system libraries

- [sceKernelInstallExceptionHandler](../../../core/libs/prx/libkernel/System/src/Exception.cpp) (libkernel) leaves faults in the system libraries, the host runtime and drivers to the crash report, though on the console a fault inside libc or libkernel reaches the handler: here that code is host code a handler cannot resume. A stack overflow ends the process, and an in-page I/O error is not delivered; the console's signals for them are not verified

## remove on Windows runs the handler after a stub has saved YMM0-15

## remove on Windows runs the handler after the raise has returned

## remove on Windows runs a queued delivery (an APC)

## change [Cancellation wait registration]

- [Cancellation wait registration](../../../core/libs/prx/libkernel/Pthread/src/Thread.cpp) (libkernel) - cancellation of a wait registered before thread exit still waits for the target to unregister, including while cancellation is disabled. A blocked handler or self-cancellation inside the interrupted wait can prevent the requester from returning. Nested waits do not restore the outer registration. Runtime-created thread exit skips C++ stack unwinding, so destructors alone cannot clean up registrations. These host progress limitations are not console measurements.

## change [waitpid and wait]

- [waitpid and wait](../../../core/libs/prx/libkernel/System/src/Process.cpp) (libkernel) reaps [posix_spawn](../../../core/libs/prx/libSceLibcInternal/Spawn.cpp) children, whose guest process IDs are the host's. On Linux the host call runs: the guest signal numbering applies in bits 8-15 for a stopped child and bits 0-6 for a killed one (7, 10, 12, 17, 18, 19, 20, 23, 29, 31 to 10, 30, 31, 20, 19, 17, 18, 16, 23, 12; Linux 16 and 30 are unmapped and throw), a continued status becomes 0x13, and guest `WCONTINUED` 4 becomes Linux 8. Unknown `options` bits fail with `EINVAL`. Without an unreaped matching child, even after another thread reaps it, the call gives `ECHILD`.

## change [execv, execvp and execve]

- [execv, execvp and execve](../../../core/libs/prx/libkernel/System/src/Process.cpp) (libkernel) replace the running image with the converted guest executable, following FreeBSD 11.4 `exec_copyin_args`: a null path is `EBADF` (measured), a null `argv` `EFAULT`, an empty path `ENOENT`; an empty `argv` and a null or unpaired `envp` are copied, `E2BIG` on their bytes; a lookup misses with `ENOENT`, a path over a regular file with `ENOTDIR`, and a regular file with no execute permission `EACCES` (0644 measured); `execvp` walks `PATH` skipping non-regular and inexecutable candidates, keeping their `EACCES`, or ends with `ENOENT`. Linux replaces through `fexecve`, returning `ENOEXEC` (measured) for a non-x86-64 target and `EACCES` for one without execute permission. A missing converted artifact throws. The replacement keeps the host `environ`, `execve`'s `envp` name overrides

## change [Host CPU check]

- [Host CPU check](../../../core/libs/prx/libkernel/System/src/HostCpu.cpp) (libkernel) - when libkernel loads on a Linux x86-64 host, it logs which of the PS5 CPU's user-mode extensions CPUID reports and throws, naming the host CPU, if any extension is missing that LLVM selects from plain C/C++ for the PS5's Zen 2 (`-march=znver2`, [feature list](https://github.com/llvm/llvm-project/blob/llvmorg-19.1.7/llvm/lib/Target/X86/X86.td#L1459-L1513)): SSE to SSE4.2, SSSE3, POPCNT, LZCNT, BMI1, BMI2, MOVBE, CMPXCHG16B, LAHF/SAHF, AVX, AVX2, FMA, F16C, and the operating system's AVX state in XCR0 (#3719). SSE4A, CLZERO and SHA, which `--to-intel` converts, and AES, PCLMULQDQ, RDRAND, RDSEED, ADX, CLFLUSHOPT, CLWB, RDPID, XSAVEOPT, XSAVEC and PREFETCHW, which compilers emit only for intrinsics or explicit prefetches, are logged but not required: a title that executes one of them on a host without it still stops with an illegal instruction. macOS hosts are not checked: some Rosetta versions execute extensions without reporting them through CPUID, but support differs by host. ANDN and RDRAND fault on an M1 with macOS 15.3.1; see the [Rosetta conversion limits](relinker.md)

## change [getrlimit](

- [getrlimit](../../../core/libs/prx/libkernel/System/src/Process.cpp) (libkernel) - `RLIMIT_CPU`, `RLIMIT_FSIZE`, `RLIMIT_CORE`, `RLIMIT_SBSIZE`, `RLIMIT_VMEM`/`AS`, `RLIMIT_NPTS`, `RLIMIT_SWAP`, `RLIMIT_KQUEUES` and `RLIMIT_UMTXP` report infinity as in FreeBSD's process-0 defaults, and `RLIMIT_DATA` mirrors the host limit; a payload process on a PS5 (firmware 12.70) reads 0x800000000 for both limits. `RLIMIT_NOFILE` reports, as both soft and hard limit, the number of descriptors after which AnyPS5 itself fails with `EMFILE`: on Linux the host's `RLIMIT_NOFILE`, whose soft limit libkernel raises to the hard limit at load, and on macOS the smaller of the host's hard limit and `kern.maxfilesperproc`, which libkernel sets as both limits at load, since macOS fails with `EMFILE` at `kern.maxfilesperproc` whatever the soft limit. A payload process on a PS5 (firmware 12.70) reads 13952 for both limits, while `getdtablesize` returns 12555 and the process can open descriptors up to 12554. XPSemu (PPSA97358) reads `RLIMIT_NOFILE` in QEMU's `os_setup_limits` and raises the soft limit to the hard one when they differ. `RLIMIT_STACK` (0x200000), `RLIMIT_RSS` and `RLIMIT_MEMLOCK` (infinity) and `RLIMIT_NPROC` (1604) report the soft and hard limits a payload process reads on a PS5 (firmware 12.70). Guest locking still follows the host: `mlock` and `sceKernelMlock` fail at the host's hard `RLIMIT_MEMLOCK` on Linux, although `RLIMIT_MEMLOCK` reports infinity. There the main thread's stack is 0x200000 as well (`pthread_attr_get_np`); here the main thread runs on the host thread's stack, whose size can differ. Whether a title process reads the same limits is unverified.

## remove turns off Winsock's report of an ICMP port-unreachable reply

## remove [MSG_DONTWAIT]

## change [MSG_WAITALL]

- [MSG_WAITALL](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) in `recv`, `recvfrom` and `recvmsg` on a stream socket is passed to the host, which returns when the buffer is full, the peer closes or an error occurs, as FreeBSD 11.4's [`soreceive_generic`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/uipc_socket.c#L1855-L1860) does; a datagram socket ignores it. It is not measured on a console, a nonblocking socket and a call that also passes `MSG_PEEK` follow the host's rules, and `SO_RCVTIMEO` bounds only the wait for the first data. Any other flag still fails with `EOPNOTSUPP`.

## change [`shutdown(SHUT_RD)`]

- [`shutdown(SHUT_RD)`](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - on a Unix stream socket FreeBSD keeps appending the peer's later data ([`uipc_send`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/uipc_usrreq.c#L936-L1001) does not check the receiver's `SBS_CANTRCVMORE`) and receives return it; here receives return 0 and the peer's send fails with `EPIPE` on Linux.

## change [Blocking receives]

- [Blocking receives](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - `shutdown(SHUT_RD)` from another thread does not end every `recv`, `recvfrom` or `recvmsg` blocked on the socket, where FreeBSD's [`sorflush`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/uipc_socket.c#L2403-L2409) wakes them all. On macOS it misses a receive on an unconnected datagram socket: XNU's [`soshutdown`](https://github.com/apple-oss-distributions/xnu/blob/xnu-12377.121.6/bsd/kern/uipc_socket.c#L4351-L4356) fails with `ENOTCONN` without flushing. A `recvmsg` that takes a zero-length datagram as `SHUT_RD` lands returns it without its `SO_TIMESTAMP` or `SO_BINTIME` record.

## change [Socket descriptor numbers]

- [Socket descriptor numbers](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel, libSceNet) - `socket`, `accept`, `socketpair`, `dup`, `sceNetSocket` and `sceNetAccept` take the lowest free number of the host descriptor table that files use, as FreeBSD 11.4 `fdalloc` takes the lowest free entry of the one process table (`kern_descrip.c`), so every number stays below `FD_SETSIZE` (1024) while fewer than 1024 descriptors are open. The number holds a duplicate of the host socket on Linux, and the socket tables map it to the socket. The host table also holds the runtime's own files, so the numbers differ from the console's; the first number `socket` and `sceNetSocket` return on a console and its `getdtablesize` are not measured. Paths that bypass the socket tables see the placeholder: libc `fdopen` on a socket opens it, and libkernel `sceKernelClose` of a libSceNet socket releases the number but leaves the libSceNet socket open. Palworld (PPSA23126), The Mound (PPSA26223) and Dying Light 2 (PPSA02262) set socket bits in a 1024-bit `fd_set`

## remove (libkernel) on Windows - a libSceNet socket keeps

## change [poll on a stream socket]

- [poll on a stream socket](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - on Linux a socket that reports `POLLHUP` reports it without `POLLOUT`, as FreeBSD 11.4's `pollscan` clears `POLLOUT` whenever it reports `POLLHUP`; Linux, like FreeBSD, reports `POLLHUP` only once both of the socket's directions are shut. FreeBSD's [`pollrescan`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/sys_generic.c#L1474-L1522), which checks the descriptors again after a wait, does not clear `POLLOUT`, so a socket that hangs up while the call waits keeps `POLLOUT` beside `POLLHUP` there, and loses it here wherever `POLLOUT` is cleared as above. Not measured on a console

## change [kevent EV_CLEAR on a socket or a pipe]

- [kevent EV_CLEAR on a socket or a pipe](../../../core/libs/prx/libkernel/Equeue/src/EdgeWatch.cpp) (libkernel) - Linux and macOS keep a host edge-triggered wait, so a wakeup the host coalesces can be missed, and Linux TCP raises `EPOLLOUT` only once a full socket becomes writable again where FreeBSD raises `sowwakeup` whenever send space is freed; on macOS an anonymous pipe write queries a zero-timeout private kqueue and a named FIFO, which `F_GETPATH` identifies by its path, still throws. `EV_CLEAR` on the timer, user and vnode filters works everywhere. Not measured on a console

## change [kevent on a pipe]

- [kevent on a pipe](../../../core/libs/prx/libkernel/Equeue/src/Kqueue.cpp) (libkernel) - host pipes are one-way, where FreeBSD's [`kern_pipe`](https://github.com/freebsd/freebsd-src/blob/release/11.0.0/sys/kern/sys_pipe.c#L422) opens both ends for reading and writing, so `EVFILT_READ` on the write end and `EVFILT_WRITE` on the read end throw; on macOS `EVFILT_WRITE` on an anonymous pipe reads the free space from a zero-timeout private kqueue, and a named FIFO, which `F_GETPATH` identifies by its path, throws, as the host reports it writable after its reader closed without `EV_EOF`. `EVFILT_WRITE` reports the free space of the host buffer, not of FreeBSD's 16 KiB one, and on Linux fires when the host says the pipe is writable rather than at `PIPE_BUF` (512) free bytes. Otherwise [`filt_piperead`](https://github.com/freebsd/freebsd-src/blob/release/11.0.0/sys/kern/sys_pipe.c#L1787-L1828) and `filt_pipewrite` are followed: `EV_EOF` once the other end closes, `EPIPE` for a write event added after the read end closed, and `NOTE_LOWAT` ignored.

## change [SO_DEBUG, SO_REUSEADDR,

- [SO_DEBUG, SO_REUSEADDR, SO_USELOOPBACK, SO_REUSEPORT, SO_TIMESTAMP, SO_BINTIME and option 0x10000](../../../core/libs/prx/libkernel/Socket/src/SocketOptions.cpp) (libkernel) - kept as bits that read back as on a PS5 (firmware 13.60, payload process), and options 0x4000 and 0x8000 are accepted and cannot be read, as there; only `SO_REUSEADDR`, `SO_REUSEPORT`, `SO_TIMESTAMP` and `SO_BINTIME` change what the socket does. `SO_REUSEADDR` and `SO_REUSEPORT` are set on the host; Linux spreads unicast datagrams across the sockets, where FreeBSD gives each to one. Option 0x10000 is only kept: if it is FreeBSD 12's `SO_REUSEPORT_LB`, two sockets that set it share a port there, where the second `bind` here fails with `EADDRINUSE`. An accepted socket takes the bits from its listener (FreeBSD 11.4's `sonewconn`); measured only for `SO_REUSEADDR` and 0x10000

## change [IP_TTL, IP_TOS, IP_MULTICAST_TTL, IP_MULTICAST_LOOP]

- [IP_TTL, IP_TOS, IP_MULTICAST_TTL, IP_MULTICAST_LOOP](../../../core/libs/prx/libkernel/Socket/src/SocketOptions.cpp) (libkernel) - kept per `AF_INET` socket with the defaults (64, 0, 1, 1), the low-byte storage of `IP_TTL` and `IP_TOS`, the one-byte forms and the `EINVAL` above 255 of the multicast options that a payload process on a PS5 (firmware 13.60) showed. `IP_TTL` and the multicast options are also set on the host socket, except a time to live of 0, which hosts refuse; `IP_TOS` is only kept, so the host's packets carry its own type of service, and the host's default time to live is not changed to 64. An accepted socket takes `IP_TTL` and `IP_TOS` from its listener, as FreeBSD's `syncache_socket` does, and an `int` `IP_MULTICAST_LOOP` keeps only its low byte, as FreeBSD 11.4's `inp_setmoptions` does; neither was measured

## change [connect to AF_UNSPEC]

- [connect to AF_UNSPEC](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - on Linux the native socket can retain its explicit local address after disconnection. Reporting the wildcard address through `getsockname` does not change that native binding

## change [mincore]

- [mincore](../../../core/libs/prx/libkernel/DirectMemory/PosixMemory.cpp) (libkernel) follows FreeBSD 11's `sys_mincore` (`sys/vm/vm_mmap.c`), not measured on the console: the address is rounded down to the page, length 0 returns 0 for a mapped start page and `ENOMEM` otherwise, an overflowing range, a range exceeding user address space, or an unmapped page returns `ENOMEM`. The address range is checked in full before writing vector chunks of up to 4096 bytes: completed chunks remain written when a later chunk returns `EFAULT`; within a failing chunk, partial bytes may be written. Pages report `MINCORE_INCORE` (0x1) when committed and 0 when reserved; actual residency, referenced and modified bits are not modelled. Java 25 LAN / DNS (PPSA99869) imports it

## change pass `FIONBIO`, `FIONREAD` and any other request on a `sceNetSocket` socket

- [ioctl, _ioctl](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) pass `FIONBIO`, `FIONREAD` and any other request on a `sceNetSocket` socket to `sceNetIoctl`, except `FIOCLEX` and `FIONCLEX`, which still go to the descriptor beneath it (a duplicate of the host socket on Linux), while `fcntl`'s `F_GETFD` and `F_SETFD` on such a socket fail with `EINVAL`. FreeBSD 11.4's [`kern_ioctl`](https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/sys/kern/sys_generic.c#L814-L820) and `kern_fcntl` keep the close-on-exec flag on every descriptor.

## change [Regular file mappings]

- [Regular file mappings](../../../core/libs/prx/libkernel/DirectMemory/PosixMemory.cpp) (libkernel) - on Linux `mmap` maps a regular file's descriptor shared or private like a shared memory object, with the same access checks; SQLite's WAL index (`-shm`) in Dusklight PPSA99305 needs it. FreeBSD 11 `mmap(2)` and shadPS4's `MemoryManager::MapFile` map regular files; the console's behaviour is not measured. Other descriptors (pipes, sockets, directories, devices) still fail with `EOPNOTSUPP`.

## change [_fstatfs]

- [_fstatfs](../../../core/libs/prx/libkernel/File/src/Stdio.cpp) (libkernel) reports the host volume of a file, not a console mount: block sizes, block counts, name length and the read-only, `nosuid` and `noexec` flags. The type, mount names, owner, filesystem id and I/O counters are 0 or empty. Sockets, pipes and kqueues return `EINVAL`, as FreeBSD's `getvnode` does. A character device, including `/dev/random` and `/dev/urandom`, reports FreeBSD 11.4's [`devfs_statfs`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/fs/devfs/devfs_vfsops.c#L225-L237) values on every host: no flags, 512-byte blocks, 2 blocks, nothing free and a 255-byte name limit. Stremio Plus (PPSA74126) reads the free space before a download and only logs the other fields

## change so Windows and SysV hosts return the same 72-byte representation

- [sceKernelVirtualQuery](../../../core/libs/prx/libkernel/DirectMemory/Export.cpp) returns [VirtualQueryInfo](../../../core/libs/SceTypes.hpp) with a one-byte flag allocation unit, a 72-byte representation with the name at byte 33 and GPU mask at byte 65; the console offsets beyond the address, protection and size fields observed in Astro Bot's AGC calls are not hardware-measured. Size and offset assertions plus a raw-byte named-mapping regression guard the host ABI. Title code agrees with this layout: of 34 calls in PPSA01494, PPSA03984, PPSA18194, PPSA21564, PPSA30839, PPSA31162 and PPSA34502, 31 pass an info size of 0x48; in the 30 instructions after the call, the 27 with the result on the stack read 64-bit values at 0x0, 0x8 and 0x10, 32-bit values at 0x18 and 0x1c and the flag byte at 0x20 (testing 0x2, 0x10 or 0x50, or masking 0x1f); one in PPSA21564 checks the name's first byte at 0x21.

## remove [flock on a directory descriptor]

## remove [Host game mode on Windows]

## change [sceKernelGetCompiledSdkVersion and sceKernelGetProsperoCompiledSdkVersion]

- [sceKernelGetCompiledSdkVersion and sceKernelGetProsperoCompiledSdkVersion](../../../core/libs/prx/libkernel/SysExports.cpp) (libkernel and libkernel_sys) - firmware's `libkernel` also carries them: Final Fantasy Resonance (PPSA31544) binds their NIDs to `libkernel`, which before this change only `libkernel_sys.prx` provided, failing to load. The SDK versions are the 32-bit fields at offsets 0x10 and 0x14 of the process parameters per the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk/blob/a7685ce8e97ce1f8a4f38253a41d54241c9124f1/crt/kernel.c#L257-L275) (firmware 11.60 payloads read 0x12590001 and 0x11600005, 0x80020016 for null); the `int (int32_t*)` signature follows [shadPS4](https://github.com/shadps4-emu/shadPS4/blob/615bcba5e21b82dc59588575f7ecbce8da09ca2c/src/core/libraries/kernel/process.cpp#L56-L62). Their result in a title process is unmeasured. Closes when: measured in a title process on a PS5

# libkernel_sys

## change [statfs and futimesat]

- [statfs and futimesat](../../../core/libs/prx/libkernel_sys/Export.Discovery.cpp) are not console-verified. `statfs` shares libkernel's host-volume statistics and incomplete guest mount identity fields with `_fstatfs`; archive-only paths throw because they have no host volume lookup. On Linux, FIFO and socket paths report their containing filesystem; this special-file behaviour is not independently measured on console. `futimesat` shares the existing timestamp implementation; descriptor-relative paths use the same host directory paths and guest-root limitations as `openat`. A null path is `EFAULT`, as FreeBSD 11.4 `kern_utimesat`, not Linux's descriptor-only extension.

## change [symlinkat]

- [symlinkat](../../../core/libs/prx/libkernel_sys/Export.cpp) shares `symlink`'s target restrictions: absolute targets throw; a parent-directory target throws when the host would not follow it to the guest path it names. Descriptor-relative destination paths have the same guest-root limitations as `mkdirat`. Console behaviour is unverified.

## change [fchdir]

- [fchdir](../../../core/libs/prx/libkernel_sys/Export.cpp) (libkernel_sys) changes the guest working directory to the descriptor's directory, on Linux through the `/proc/self/fd` link target. It returns `EBADF` for a descriptor that is not open, `EINVAL` for a pipe or socket, as FreeBSD `getvnode` does for a descriptor without a vnode, and `ENOTDIR` for any other descriptor that is not a directory. It checks search permission on the directory with `faccessat`, which fails with `EACCES` as FreeBSD `change_dir` does. Console behaviour is unverified

## change [_execve]

- [_execve](../../../core/libs/prx/libkernel_sys/AdditionalExports.cpp) (libkernel_sys) merges host `environ` with `envp` name overrides instead of replacing the environment. A null path and `#!` throw. FreeBSD 11.4 [`do_execve`](https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/sys/kern/kern_exec.c#L433-L465) uses descriptor-based execution for a null pathname; that activation is unmodelled. Whether this export shares libkernel `execve`'s measured null-path `EBADF` is unverified. Mount `MNT_NOEXEC`, write-open `ETXTBSY` and directory search permissions are unmodelled. Converted-target and host restrictions follow libkernel exec. Console error ordering and plain ELF acceptance are unverified.

## remove [readlink](

## change [fchown]

- [fchown](../../../core/libs/prx/libkernel_sys/Export.cpp) (libkernel_sys) - ownership is not modelled: the guest's own owner and group (0) and the unchanged value (-1) are accepted, a descriptor that is not open fails with `EBADF`, and any other owner or group throws, naming it. The check reads the descriptor with `fstat`. The console's ownership rules are unverified. Morrowind (`mshivam019/morrowind-ps5`) imports it

## change [linkat]

- [linkat](../../../core/libs/prx/libkernel_sys/Export.cpp) (libkernel_sys) resolves `AT_FDCWD` (-100) and absolute paths as `link` does, and flags other than `AT_SYMLINK_FOLLOW` (0x400) return `EINVAL`, as in FreeBSD 11. Any other relative path is joined to the descriptor's host directory, found the same way as for `fchdir`, so guest path aliases and case-insensitive name matching do not apply to it, and a `..` component is not kept inside the guest root. It returns `EBADF` for a descriptor that is not open and `ENOTDIR` for one that is not a directory. Without `AT_SYMLINK_FOLLOW` a symbolic link as the source is linked itself, as in FreeBSD: on Linux and macOS through the host's `linkat` with flag 0. Console behaviour is unverified

# shader

## remove winpthreads initializes a statically initialized rwlock

## remove [Shader cache directories on SMB shares]

# libSceFreeType

## change with an LP64 point size and result

- [FT_Get_Track_Kerning](../../../core/libs/prx/libSceFreeType/src/TrackKerning.cpp) (libSceFreeType) - console signature and errors are unverified; the adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftobjs.c) with an LP64 point size and result, and leaves the result untouched on error.

## change [FT_Set_Var_Design_Coordinates]

- [FT_Set_Var_Design_Coordinates](../../../core/libs/prx/libSceFreeType/src/Variations.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftmm.c)

## change [FT_Get_Var_Design_Coordinates]

- [FT_Get_Var_Design_Coordinates](../../../core/libs/prx/libSceFreeType/src/Variations.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftmm.c)

## change [FT_Set_Var_Blend_Coordinates]

- [FT_Set_Var_Blend_Coordinates](../../../core/libs/prx/libSceFreeType/src/Variations.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftmm.c)

## change [FT_Get_Var_Blend_Coordinates]

- [FT_Get_Var_Blend_Coordinates](../../../core/libs/prx/libSceFreeType/src/Variations.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftmm.c)

## change [FT_Set_MM_Blend_Coordinates]

- [FT_Set_MM_Blend_Coordinates](../../../core/libs/prx/libSceFreeType/src/Variations.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftmm.c)

## change [FT_Set_MM_Design_Coordinates]

- [FT_Set_MM_Design_Coordinates](../../../core/libs/prx/libSceFreeType/src/Variations.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftmm.c)

## change [FT_Get_Sfnt_Table]

- [FT_Get_Sfnt_Table](../../../core/libs/prx/libSceFreeType/src/SfntTable.cpp) (libSceFreeType) - console signature is unverified; the adapter returns the bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftobjs.c) table pointer unchanged, so the guest reads the native structures, whose public layouts match the console's LP64 ones. The tables belong to the face and live as long as it does

## change [FT_GlyphSlot_Embolden]

- [FT_GlyphSlot_Embolden](../../../core/libs/prx/libSceFreeType/Export.cpp) (libSceFreeType) - console signature is unverified; the adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftsynth.c) for outline and bitmap slots, copying in the guest slot's outline point changes before the call and republishing the slot after it

## change [FT_GlyphSlot_Oblique]

- [FT_GlyphSlot_Oblique](../../../core/libs/prx/libSceFreeType/Export.cpp) (libSceFreeType) - console signature is unverified; the adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftsynth.c), applying the shear to the native outline after copying in the guest slot's point changes and republishing the slot

## change [FT_Bitmap_Embolden]

- [FT_Bitmap_Embolden](../../../core/libs/prx/libSceFreeType/src/Bitmap.cpp) (libSceFreeType) - console signature and errors are unverified; the adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftbitmap.c) with LP64 strengths. The bitmap buffer is reallocated by the native library, so it must come from `FT_Bitmap_Copy`, `FT_Bitmap_Convert` or a glyph slot, as in the native API

## change console signature and key numbering are unverified

- [FT_Get_PS_Font_Value](../../../core/libs/prx/libSceFreeType/src/PsFontValue.cpp) (libSceFreeType) - console signature and key numbering are unverified; the adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftobjs.c) and copies the native value into the guest buffer only when it fits, as natively. The key list follows bundled FreeType's `t1_ps_get_font_value`, and only the Type 1 driver is tested

## change [FT_Outline_Render]

- [FT_Outline_Render](../../../core/libs/prx/libSceFreeType/src/OutlineRender.cpp) (libSceFreeType) - console signature, `FT_Raster_Params` layout and errors are unverified; the adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftoutln.c) with an LP64 parameter block (96 bytes, clip box at 64). The outline is rendered from a native copy, a bitmap target is written in place, and `gray_spans` is called with the native spans through a trampoline using the guest's calling convention. `black_spans`, `bit_test` and `bit_set` throw because the native renderer does not use them

## change [FT_Stroker_BeginSubPath]

- [FT_Stroker_BeginSubPath](../../../core/libs/prx/libSceFreeType/src/Stroker.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftstroke.c)

## change [FT_Stroker_LineTo]

- [FT_Stroker_LineTo](../../../core/libs/prx/libSceFreeType/src/Stroker.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftstroke.c)

## change [FT_Stroker_EndSubPath]

- [FT_Stroker_EndSubPath](../../../core/libs/prx/libSceFreeType/src/Stroker.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftstroke.c)

## change [FT_Stroker_ConicTo]

- [FT_Stroker_ConicTo](../../../core/libs/prx/libSceFreeType/src/Stroker.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftstroke.c)

## change [FT_Stroker_CubicTo]

- [FT_Stroker_CubicTo](../../../core/libs/prx/libSceFreeType/src/Stroker.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftstroke.c)

## change [FT_Stroker_Set]

- [FT_Stroker_Set](../../../core/libs/prx/libSceFreeType/src/Stroker.cpp) (libSceFreeType) - console signature is unverified; the adapter forwards to bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftstroke.c)

## change [FT_Select_Charmap, FT_Set_Charmap

- [FT_Select_Charmap, FT_Set_Charmap, FT_Get_First_Char, FT_Get_Next_Char](../../../core/libs/prx/libSceFreeType/Export.cpp), [FT_Get_Glyph_Name, FT_Get_Name_Index, FT_Get_Postscript_Name](../../../core/libs/prx/libSceFreeType/src/Names.cpp) (libSceFreeType) - console signatures, naming rules and errors are unverified; the LP64 adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftobjs.c). Iteration uses the low 32 input bits and updates only the selected guest charmap; charmap fields are read-only copies. PostScript names borrow native face storage and remain valid only while the face is alive

## change [FT_Cos, FT_Sin

- [FT_Cos, FT_Sin, FT_Tan, FT_Vector_Unit and FT_Angle_Diff](../../../core/libs/prx/libSceFreeType/src/Trigonometry.cpp) (libSceFreeType) - console ABI/version and CORDIC equivalence are unverified; the LP64 adapter follows bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/fttrigon.c). Angle differences whose signed 64-bit subtraction overflows throw; the bundled source's subtraction is undefined there.

## change [FT_Get_Advance and FT_Get_Advances]

- [FT_Get_Advance and FT_Get_Advances](../../../core/libs/prx/libSceFreeType/src/Advances.cpp) (libSceFreeType) - console signatures, errors and version-specific behavior are unverified; the LP64 guest adapter follows the bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftadvanc.c). Each fast query runs twice to find the slots FreeType wrote and throws if the two runs return different errors.

## change [FT_Request_Size]

- [FT_Request_Size](../../../core/libs/prx/libSceFreeType/src/SizeRequest.cpp) (libSceFreeType) - console signature, request layout and errors are unverified; the guest request follows the LP64 public headers of the bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/include/freetype/freetype.h). Host overflow behavior remains that of the bundled build.

## change [FT_Set_Transform]

- [FT_Set_Transform](../../../core/libs/prx/libSceFreeType/Export.cpp) (libSceFreeType) - console ABI, transform arithmetic and FreeType-version equivalence are unverified. The name and NID `bcM5xfX2SeA` come from the [PS5 3.20 inventory](https://github.com/DNNDHH/PS5-3.20_Libs/blob/b2a77c09cd71c01f34c790cfbe98c751a13262ad/libSceFreeTypeOt.c); the 32-byte LP64 matrix, 16-byte vector, null defaults and glyph behavior follow bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftobjs.c). Native arithmetic limits remain those of the host library.

## change (../../../core/libs/prx/libSceFreeType/src/GuestObjects.cpp)

- [libSceFreeType](../../../core/libs/prx/libSceFreeType/src/GuestObjects.cpp) (libSceFreeType) - private fields (`driver`, `memory`, `stream`, `sizes_list`, `extensions`) and `subglyphs` stay null. Face, size and glyph-slot records are copies. Only edits to outline points and flags are written back before `FT_Render_Glyph`; replacing arrays or exceeding the host `FT_Pos` range throws. On macOS, native FreeType symbols remain exported and could resolve guest imports without adaptation; Linux hides them with `--exclude-libs`.

## remove [FT_New_Memory_Face]

## change [FT_Set_Char_Size]

- [FT_Set_Char_Size](../../../core/libs/prx/libSceFreeType/Export.cpp) (libSceFreeType) - console ABI, FreeType version and error compatibility are unverified. The name and NID `xuY99Qcb108` are in the [PS5 3.20 inventory](https://github.com/DNNDHH/PS5-3.20_Libs/blob/b2a77c09cd71c01f34c790cfbe98c751a13262ad/libSceFreeTypeOt.c); the LP64 signature and behavior follow bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftobjs.c), not a console measurement. After applying its defaults and minimum-size clamp, requests whose `dimension * dpi + 36` exceeds the host's signed `FT_Long` range throw before the native call.

# libfreetype

## change [FT_Gzip_Uncompress]

- [FT_Gzip_Uncompress](../../../core/libs/prx/libfreetype/src/Gzip.cpp) (libfreetype) - the console's FreeType version and build options are unverified. The call goes to the bundled FreeType 2.15.0 [`FT_Gzip_Uncompress`](https://github.com/freetype/freetype/blob/VER-2-15-0/src/gzip/ftgzip.c), built with its internal zlib, so it returns FreeType's errors: `Invalid_Argument` for a null memory, output or length and when `inflateInit2` fails, `Array_Too_Large` when the output is too small, `Invalid_Table` for corrupt data and `Out_Of_Memory` when `inflate` cannot allocate. A console FreeType built without zlib would return `Unimplemented_Feature` instead. zlib's allocations go through the guest memory record's `alloc` and `free`. Lengths are 64-bit, as in the console's LP64 `FT_ULong`. FreeType truncates lengths to zlib's 32-bit `uInt`

## change [FT_Set_MM_WeightVector, FT_Set_Named_Instance]

- [FT_Set_MM_WeightVector, FT_Set_Named_Instance](../../../core/libs/prx/libfreetype/src/MultipleMasters.cpp) (libfreetype) - the console's FreeType version is unverified. Both call the bundled FreeType 2.15.0 functions on the host face of a face opened through libSceFreeType, then refresh the guest face record, its size and its glyph slot through libSceFreeType's `FreeTypeSyncFace_nid_no_patch`. Weights cross as the console's 64-bit `FT_Fixed`. Only as many weights as the face has designs are read, the count FreeType's Type 1 driver reads; the count comes from `FT_Get_MM_WeightVector`. Only TrueType variation fonts are tested; FreeType has no TrueType weight vector setter, so a successful `FT_Set_MM_WeightVector` on an Adobe Multiple Master font is not exercised

## change [Metadata queries]

- [Metadata queries](../../../core/libs/prx/libfreetype/src/FontMetadata.cpp): Console signatures, backend version, error order and interoperability between the separately inventoried modules remain unmeasured. The four implemented BDF/property, charset, SFNT language-tag and FNT header queries follow public FreeType and pinned backend `37515cf56ba3349656049edbed89ffc6f6466f2d`, using the existing guest-face adapter. Returned strings and tag bytes belong to the face. Generated BDF/SFNT/FNT fixtures test data, errors and output preservation through both export forms against that backend; they establish adapter behavior only. Foreign native face handles, forwarding from `libSceVshFreeType` and title compatibility are not established.

# libSceFreeTypeOt

## change [Forwarded FreeType exports]

- [Forwarded FreeType exports](../../../core/libs/prx/libSceFreeTypeOt/CMakeLists.txt) use the existing typed guest wrappers in a single libSceFreeType dependency. macOS and Linux retain the dependency and resolve its exports without duplicating wrappers or ownership state. This preserves the existing wrapper contracts; it does not establish equivalence with every firmware revision.

# libSceFreeTypeOptOl

## change [FT_Get_PFR_Advance, FT_Get_PFR_Kerning and FT_Get_PFR_Metrics]

- [FT_Get_PFR_Advance, FT_Get_PFR_Kerning and FT_Get_PFR_Metrics](../../../core/libs/prx/libSceFreeTypeOptOl/Export.cpp) use the LP64 face adapter and bundled [FreeType 2.13.3](https://github.com/freetype/freetype/blob/42608f77f20749dd6ddc9e0536788eaad70ea4b5/src/base/ftpfr.c) through [Pfr.cpp](../../../core/libs/prx/libSceFreeType/src/Pfr.cpp). A null face returns Invalid_Argument (6) without writing outputs or calling host imports, matching [FreeType 2.4.11](https://github.com/freetype/freetype/blob/VER-2-4-11/src/base/ftpfr.c) and [BunnyFl's firmware 13.42 Unicorn report](https://github.com/boykopovar/AnyPS5/pull/9646#issuecomment-6405909027). That report attributes a 2.4.11 version to Ol disassembly and finds these NIDs in OptOl and Ol under logical library libSceFreeType; it does not run real-face paths or establish all firmware versions. This implementation exports them only from OptOl; Ol remains missing. Sony prototypes, guest layouts, module/library versions and nonnull-face equivalence remain unverified. Invalid PFR advance indices write zero as the bundled service does; non-PFR advance errors leave output untouched, while non-PFR metrics write fallback values before returning the format error. Those nonnull rules still follow 2.13.3 and have not been measured in the console modules.

# libSceAgcDriver

## change [Native multisampled depth clears]

- [Native multisampled depth clears](../../../core/libs/prx/libSceAgcDriver/Graphics/src/DepthSurface.cpp) accept the recognized HTILE mask kernel's direct full-range dispatch after its GPU writes complete. Every metadata byte needs tracked driver-store coverage since notification, no intervening CPU or depth write, and HTILE words proving the current clear value of zero or one. Partial, indirect and unproven producers remain unsupported. A clear in a discarded batch refuses sampling, not undone. A later mask clear or whole-range fill supersedes a noted or armed, unconsumed transition and is recollected under the same proof. Existing sampled views retain the native image, and guest depth publication is limited as the next entries state. Private host imports that lose tracking and copied or mirrored HTILE uploads remain unsupported. Clear-word encoding and console equivalence remain unmeasured on PS5 hardware.

## change [Native multisampled depth sampling]

- [Native multisampled depth sampling](../../../core/libs/prx/libSceAgcDriver/Graphics/src/DepthSurface.cpp) accepts numeric D16 or D32, and D32 with an 8-bit stencil plane whose state is in HTILE or, with a depth-only HTILE, in the plane, two/four/eight samples, one Z_X slice and mip, and pipe-aligned HTILE, or a depth-only HTILE that is not pipe-aligned whose words are all one clear word, without VRS, with ITERATE_256 on or off: the initial import reads no compressed Z planes, and Mesa's HTILE clear words (`radv_get_htile_fast_clear_value`) and Addrlib's HTILE footprint do not depend on ITERATE_256, which `ac_descriptors.c` ties to TC reads of compressed MSAA HTILE. Sampling eligibility is recorded before the attachment's first host clear: every HTILE word must prove the same initial clear of zero or one and, with the stencil in HTILE, SMem 0 (the stencil holds `DB_STENCIL_CLEAR`), or with a depth-only HTILE every stencil plane byte must equal it; and the complete sample-aware depth, stencil and HTILE ranges must be accessible and write-watched. Unsupported initial state or device sampling support retains attachment rendering but sampling throws; eligibility is never retried. Sampling rejects later guest writes, queued external GPU writes and unproven HTILE clear/fill transitions. A fill of the whole HTILE, or a one-byte fill of the whole stencil plane (a stencil clear), is proven at the next sample like an HTILE mask clear: complete tracked stores since the fill, or a fill still queued that is the one write recorded over the range since it was noted (a fill noted again once that write is recorded counts once), and every word proving the depth and, with the stencil in HTILE, the stencil clear, or every plane byte the fill byte; partial fills, an HTILE mask clear of a target with stencil, and an HTILE fill noted while an HTILE mask clear dispatch is pending (from its notification until a sample takes it) are refused. A queued fill of more than 64 KiB is stored through a host import, so where host imports are compared rather than write-watched (on Linux where the import probe finds that imports resolve write protection) its HTILE is no longer write-watched after the store and the fill is refused. A stencil plane whose exact footprint a resident multisampled R8 colour target of the same sample count covers takes its value from that target's newest uniform content (a fill it absorbed, a CMASK fast clear, or a recorded clear with no draw since), and a plane fill is proven the same way, without reading guest memory; any colour target over the depth or HTILE, or a colour draw over a plane taken this way, refuses sampling, and other colour content over the plane leaves it unproven as listed below. A descriptor without metadata whose XOR and ITERATE_256 match is sampled from the decompressed host image only after an observed in-place expand, a draw over the target with `DB_RENDER_CONTROL.DEPTH_COMPRESS_DISABLE` and, with a stencil plane, `STENCIL_COMPRESS_DISABLE`, and until an HTILE clear or fill, a plane fill or a clear draw; a later depth write that recompresses tiles is not observed. Other metadata is refused. A guest read over the depth or HTILE range of a surface the host has not written since import (draws with depth or stencil writes, depth/stencil copies, storage write-back; not clears after a proven HTILE clear) retires it instead of throwing; that a draw without those writes leaves the console's Z planes and HTILE unchanged is inferred, not measured. Arbitrary guest depth import, raw-bit sampling, arrays and storage access remain unimplemented; stencil plane sampling is listed below. The block footprint follows main's AMD Addrlib thin-block rule; the accepted HTILE clear words and PS5 equivalence are not measured on console hardware. PPSA99902's historical resident eight-sample D32 reader is documented in [#419](https://github.com/boykopovar/AnyPS5/pull/419#issuecomment-6105597729).

## change [Frame replay]

- [Frame replay](../../../core/libs/prx/libSceAgcDriver/tools/FrameReplay.cpp) (libSceAgcDriver) orders the calls of different captured threads only by their start (a call starts once every earlier call has started), so the driver sees a schedule the title could have produced, not necessarily the one it did. CPU stores a title made from threads that never call the driver are known only by the next recorded call, so the replay applies them early or late when a GPU wait needs them and derives a value from the wait's reference when no recorded store satisfies it (`of_them_synthesized`). Pacing compares the number of submissions in flight, not what they hold. Prologue registrations of shaders whose memory the title reused after registering them fail and are counted (`stale_registrations`). The title's image range must be free in the replaying process.

## remove [Depth surfaces over compared shared memory]

## change [Linear color targets]

- [Linear color targets](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Draw.cpp) (libSceAgcDriver) with no host import are drawn synchronously (copied in, drawn, waited for, copied back), where the console renders into memory in stream order, unless the draw can make an import that keeps them write-watched. It makes one for a target in registered, writable memory only when the whole import run is write-watched and the import probe keeps the import watched. Runs with memory outside the write watch and devices whose imports are compared stay synchronous: a compared import makes every refresh of the resident image compare the whole target. A target over an existing import is resident, compared or not. `APS5_NO_RESIDENT_LINEAR=1` keeps every linear target synchronous.

## remove [Windows shared host imports]

## remove Windows host-pointer imports of the guest mapping itself

## remove [Mixed host import ranges]

## change [Compressed FMASK reads]

- [Compressed FMASK reads](../../../core/libs/prx/libSceAgcDriver/Graphics/src/MultisampleTarget.cpp) without an exact resident native owner throw. Native reads require two or eight fragments, one per sample, one slice and mip, pipe-aligned DCC/CMASK, Z_64KB_X FMASK and unchanged, disjoint planes, each watched or in a host import the Linux write-watch probe compares (kept as a copy and compared at most once per collect epoch). The host stores independent samples and its FMASK view holds the packed value of a fully expanded surface, `0x76543210` for eight samples and `0x02` for two (AMD PAL `c5e80007`, `Gfx9Fmask::GetPackedExpandedValue`); the shader's FMASK expansion turns the two-sample value into `0x10`, four bits per sample as Mesa `mesa-25.0.0` `nir_lower_ms_txf_to_fragment_fetch` reads it. Console equivalence is unmeasured. Other layouts, standalone compressed decoding, guest publication and recipe reuse remain unsupported. Metadata writes invalidate the native view, including same-value stores, except a same-value CPU store to a compared plane.

## change (libSceAgcDriver): while a recorder is active a replacement credits nothing

- [Host import refresh](../../../core/libs/prx/libSceAgcDriver/Graphics/src/GuestBufferMemory.cpp) (libSceAgcDriver): while a recorder is active a replacement credits nothing for the imports it replaces and an eviction frees nothing until the recorder completes, so a replacement needs budget for old and new bytes together. Imports a replacement replaces stay pinned until it is created, so pinned bytes can exceed the budget by them until then. A run split by a held build, the budget or a failed import is regrown only by a build that rebuilds its address space; a higher VK_EXT_memory_budget report is seen only when the budget is next computed. A range imported in windows is not regrown. A request from outside a build is refused while a build holds an import it would replace.

## remove [Long Windows pipeline-cache paths]

## remove [Widened epoch collects on Windows]

## remove [Decommitted page in a committed slab]

## change [Host report]

- [Host report](../../../core/libs/prx/libSceAgcDriver/Execution/src/HostReportVulkan.cpp) (libSceAgcDriver, `ANYPS5_HOST_REPORT=1`): it was read on Linux with a software Vulkan device and on macOS 27.2 (Rosetta 2, Apple M4 Pro) with MoltenVK 1.4.2, whose decoded version matches its `driverInfo`. Under Rosetta 2 the CPU model is the translated `VirtualApple @ 2.50GHz` and the CPU check prints `unavailable`. The list of required Vulkan items in `HostReportVulkan.cpp` mirrors the checks of `VulkanDevice.cpp` by hand: a new hard requirement added there must be added to the list, or the start fails with the older single-item message. Closes when: the list is built from the checks of `VulkanDevice.cpp` instead of by hand.

## change [Stall prompt message box]

- [Stall prompt message box](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Queues/SubmissionRing.cpp) (libSceAgcDriver, `ANYPS5_STALL_PROMPT=1`) - on macOS the box is requested on the main queue through `Aps5RunOnMainThread_nid_no_patch`, and whether SDL's macOS message box works there is unmeasured: no macOS run has opened the box. On Linux nothing dispatches to the main thread, so the box opens on the thread whose wait expired, where SDL's header asks for the main thread for a box without a parent; whether that matters there is unmeasured.

## change [Stall prompt window behaviour]

- [Stall prompt window behaviour](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Queues/StallPrompt.cpp) (libSceAgcDriver, `ANYPS5_STALL_PROMPT=1`) - the box is modal while the stalled wait holds its thread. How the window system handles focus, the title window and presentation during that wait is unmeasured on Linux and macOS; the tests inject the presenter and open no window.

## remove [Owned draw input copies]

## change [Draw finisher]

- [Draw finisher](../../../core/libs/prx/libSceAgcDriver/Execution/src/Driver/Draw/DrawPipeline.cpp) (`APS5_DRAW_PIPELINE`) - opt-in.

# libSceVideoOut

## change [Mouse capture and delta scaling]

- [Mouse capture and delta scaling](../../../core/libs/prx/libSceVideoOut/src/MouseInput.cpp) (libSceVideoOut) - the console's mouse reports relative motion only, so a host cursor can never coincide with the title's cursor; while a title has a mouse open and the window is focused the host cursor is hidden and captured (SDL relative mode, released on focus loss). Motion deltas are scaled from the presented image's size in window units to the title's display resolution with sub-pixel carry; the console's deltas are counts, so a title that applies its own sensitivity moves its cursor that much faster than the host pointer would have. The scale takes SDL's relative motion in logical window units, the units of `SDL_GetWindowSize`, and a drawable larger than the window does not change the scale.

## change [HDR output]

- [HDR output](../../../core/libs/prx/libSceVideoOut/src/HostHdrProbe.cpp) (libSceVideoOut, libSceSystemService) - HDR output is never reported and output stays SDR: SDL2 and Vulkan expose no output HDR state, and a surface can offer HDR10 formats with HDR off (KDE Wayland with RADV). The console's events for an HDR change are unknown. Console HDR settings (calibrated peak, the SDR-in-HDR conversion block) are not modelled.

## change [Fullscreen on a real window manager]

- [Fullscreen on a real window manager](../../../core/libs/prx/libSceVideoOut/src/DisplayWindow.cpp) (libSceVideoOut) - leaving fullscreen asks SDL for the size the window had before when the window did not come back to it, and the cursor is hidden through `SDL_ShowCursor` while fullscreen without an open sceMouse handle. Both were checked against a fake window and a headless X server without a window manager; the transitions on a desktop window manager and macOS were not measured.

## change [Bluetooth DualSense haptics]

- [Bluetooth DualSense haptics](../../../core/libs/prx/libSceVideoOut/src/PadInput.cpp) (libSceVideoOut) - the controller's queue depth and the console's filter are unmeasured; the host-side motor/haptics interplay was measured on Windows 11 with a DualSense. Vibration ports are averaged to 3 kHz in 16-frame boxes (not the console's low-pass) and sent as report 0x32, one 32-frame block once two are buffered, at most every 10.67 ms, following the title's audio clock. The report asks the controller to queue 64 frames (21 ms) to absorb Bluetooth jitter and clock drift; 16 dropped out about once a second. The host buffer keeps the newest 160 frames (53 ms). `scePadSetVibration` rumble goes out as SDL's report 0x31 with audio haptics off; the stream resends its own 0x31 100 ms after the rumble stops, as haptics came back changed without it. A failed write silences the vibration ports, without rumble, until the controller reconnects. Not run on Linux or macOS. With the haptics stream open, a `scePadSetVibration` step feels slightly weaker and smoother than with `openHaptics` skipped; skipped, it matches USB and the console's rumble in Astro's Playroom. Adaptive triggers are unchanged. The console rumble there is haptics audio, so a title that uses both is still needed. Closes when: the clock difference and the rumble interplay are measured on a title that uses both.

# relinker

## change [Runtime-loaded modules](

- [Runtime-loaded modules](../../../core/relinker/relinker/src/guest/GuestModuleBuilder.cpp) (`--module-dir`) are mapped early for bindings. Linux defers their initialization to an explicit load of each module; a standard SDK folder module is deferred when the executable imports `sceKernelLoadStartModule` and nothing needs it; its standard SDK dependencies stay started. Console order and arguments are unmeasured. On Linux, loading a deferred `--module-dir` module does not start its deferred dependencies. On macOS, a module another module needs starts at startup without arguments.

## change [Unscoped imports on Linux]

- [Unscoped imports on Linux](../../../core/relinker/elfpatcher/src/linux/LinuxElfPatcher.cpp) - in an executable or bundled module that names a dependency with `.sprx`, `.suprx` or `.debug_prx`, as homebrew built with the [ps5-payload-dev SDK](https://github.com/ps5-payload-dev/sdk) does, an import without a module that is named by symbol is bound to the NID of that name only. The name as written is not tried first, because the host loader also searches the host C library, which exports `malloc` or `pthread_create` under their names. A name that a bundled module exports still binds to that module, as does a bundled module's import of a name the executable exports, and such a dependency loads the `.prx` library of the same stem. Unqualified imports of other executables and bundled modules are still bound by name.

## change byte-identical overlapping `PT_LOAD`s

- The protection the console gives a range mapped by two byte-identical overlapping `PT_LOAD`s is not checked. The relinker gives it the later segment's protection by trimming the earlier segment to the later one's start ([Linux](../../../core/relinker/elfpatcher/src/linux/LinuxElfPatcher.cpp), [macOS](../../../core/relinker/elfpatcher/src/windows/WindowsLoadImage.cpp)): an earlier executable segment loses execute on the overlapped bytes, and an earlier read-only one becomes writable outside `PT_GNU_RELRO` on Linux and everywhere on macOS, which has no RELRO step. This accepts the layout of PPSA99770 #12183, PPSA99573 and PPSA92013, a read-only segment over the `PT_GNU_RELRO` start of a following read-write one. Differing bytes (#10564), an overlap past the later segment, a shared start address, and an executable-and-writable flag combination at a boundary that is not page-aligned (which would share a read-write-execute page in the macOS image) are still refused.

## change a relocation or `lea` target outside every unwind function

- In the [code analysis](../../../core/relinker/relinker/src/analysis/CodeInstructionCollector.cpp) of the macOS output for such images, a relocation or `lea` target outside every unwind function is followed as code only when its linear decoding, up to the first jump, return or trap, the next unwind function or 256 instructions, holds an `fs:[disp32]` access, or when it is 16-byte aligned, starts less than 256 bytes after an unwind function and ends in a jump, return or trap. Every other such target is taken as data and counted in one message. A TLS access of another form, such as `mov rax, fs:[rax]`, or a `gs` instruction in code reached only through such a target is therefore not rewritten or trapped. Other fs and gs instructions do not tell code from data there: string bytes decode as these prefixes, and in two measured titles about 2,500 of about 5,500 such targets decode to one before their first jump.

## change that have unwind functions, or symbol functions without

- In the [code analysis](../../../core/relinker/relinker/src/analysis/CodeInstructionCollector.cpp) of the macOS output for images without `PT_SCE_DYNLIBDATA` that have unwind functions, or symbol functions without `--function-symbol-roots`, a TLS or GS access is not rewritten in code reached only through an address that a REX.W `LEA` outside those functions computes, unless on some path of at most 64 instructions the register is the target of an indirect call or jump, is stored or pushed, stays in an argument register at a call or is returned in `rax`. Paths follow direct jumps, both edges of conditional branches and calls, across which only `rbx`, `rbp` and `r12` to `r15` keep the register; `test`, `cmp` and register moves keep it. A path ends at any other write to it, a memory access through it, a VEX, EVEX or XOP instruction or a branch to before the `LEA`, and the search ends after 256 instructions. Other targets are taken as data.

## change In executables and guest modules with a `PT_SCE_DYNLIBDATA` segment

- In executables and guest modules with a `PT_SCE_DYNLIBDATA` segment, the [code analysis](../../../core/relinker/relinker/src/analysis/CodeInstructionCollector.cpp) of the macOS output follows code only from the end of `PT_INTERP`, or of the `/libexec/ld-elf.so.1` string that begins the segment when no `PT_INTERP` covers it, as in OpenOrbis modules, to the end of the PLT after the last function of the unwind table, or to the end of that function when the PLT comes before the code, as in the `libSceFios2.prx` and `libc.prx` that CUSA02636 bundles (PLT at 0xc8); the pipeline's scans of executables above stop at this same end, also when the PLT comes before the code. A guest module with PLT relocations and no PLT before or after its unwind functions, or with a PLT that overlaps one, fails as the executable does. Code after that end is not analyzed, such as the `DT_FINI` routine without an unwind entry that follows the last unwind function in both modules and that the macOS output calls when the program exits: a TLS access in it is not rewritten, the ELF entry point, `DT_INIT`, `DT_FINI`, a branch or a pointer into it is ignored, and a function symbol or init/fini array entry pointing into it fails the conversion.

## change that is all zero, like the null symbol

- A relocation against a dynamic symbol entry that is all zero, like the null symbol, takes the value 0 plus its addend, as the gABI defines for `STN_UNDEF` ([pipeline](../../../core/relinker/relinker/src/pipeline/RelinkerPipeline.cpp)). The Linux output imports such an entry as an unnamed weak symbol, which the host loader resolves to 0; the macOS output writes the value into the slot ([relocation builder](../../../core/relinker/elfpatcher/src/windows/WindowsRelocationBuilder.cpp)). What the console's loader does with such an entry is not measured. OliSe Player (PPSA01153) has seven of them, and its code calls through those slots only when they are not 0 ([#4437](https://github.com/boykopovar/AnyPS5/issues/4437)).

## change `STV_INTERNAL` visibility fails the conversion

- An executable relocation against a symbol the executable defines with `STB_LOCAL` binding or `STV_HIDDEN` or `STV_INTERNAL` visibility fails the conversion ([pipeline](../../../core/relinker/relinker/src/pipeline/RelinkerPipeline.cpp)): the gABI binds such a reference to that definition, and resolving it there in the Linux and macOS outputs is not implemented. No title with such a relocation is known.

## change `--to-avx` (

- `--to-avx` ([matcher](../../../core/relinker/codegen/src/x86/Amd64OnlyInstructionMatcher.cpp)) applies the BMI1, BMI2, CLWB and RDPID lowerings of `--to-rosetta` and adds TZCNT, LZCNT and MOVBE, for hosts with AVX but without AVX2, such as the Sandy Bridge and Ivy Bridge CPUs of 2011 and 2012 Macs. AVX2, F16C, FMA, PDEP, PEXT, RDRAND and RDSEED are not lowered, so a title that reaches one of them still raises an illegal instruction; Sandy Bridge has neither RDRAND nor RDSEED, so the `--to-rosetta` RDSEED-to-RDRAND rewrite would not help there. It requires `--macos`: the Linux runtime stops at start-up when the host lacks BMI1, BMI2, LZCNT, MOVBE or AVX2 and do not yet read which of them a conversion lowered.

# libSceLibreSsl3

## change [X509_up_ref and X509_get_version]

- [X509_up_ref and X509_get_version](../../../core/libs/prx/libSceLibreSsl3/src/X509.cpp) - X509_get_version queues its ASN.1 errors in the libSceLibreSsl queue without file or line, while the firmware module keeps its own queue. libSceLibreSsl3 importers read that queue with ERR_get_error, which resolves to libSceLibreSsl by dependency lookup. The X509 and X509_CINF offsets follow [LibreSSL 4.0.0 x509_local.h](https://github.com/libressl/openbsd/blob/ce488b78e0bd994780569df718596b9776ff681a/src/lib/libcrypto/x509/x509_local.h), match 2.5.4 and are not measured on the console. Signed-counter overflow at INT32_MAX and null certificates, certificate info and integer data with a positive length, undefined upstream, throw without mutation. Closes when: the offsets and the error queue are measured on the firmware module.

## change [EVP digest helpers]

- [EVP digest helpers](../../../core/libs/prx/libSceLibreSsl3/src/EvpDigest.cpp) - host fallback differs from [13.42 native-module emulation](https://github.com/boykopovar/AnyPS5/pull/10960#issuecomment-6402692742): independent modules use 48/40-byte contexts and state-size offsets 0x68/0x44. Host ELF lookup instead shares legacy 120/48-byte records with the opaque l3 types. Custom methods require this layout and SysV callbacks; untagged foreign layouts cannot be detected. Our new/init/free helpers follow [4.0 operation order](https://github.com/libressl/openbsd/blob/ce488b78e0bd994780569df718596b9776ff681a/src/lib/libcrypto/evp/evp_digest.c). Fallback version, error-queue and retry behaviour remain legacy; full 4.0 equivalence is unverified. Native layout/routing interoperability is unverified. macOS execution, physical-console behaviour and other firmware layouts/routing remain unverified.

## change [Common EVP imports]

- [Common EVP imports](../../../core/libs/prx/libSceLibreSsl3/Export.cpp) require implemented legacy providers and retain their version, error-queue and retry semantics; full LibreSSL 4.0.0 API parity is unverified. ELF dependency lookup supplies these providers. The firmware 13.42 availability of `HMAC_Init` is unknown. Native layout/routing interoperability remains unverified.

# libSceLibreSsl

## change [SSL I/O socket transport]

- [SSL I/O socket transport](../../../core/libs/prx/libSceLibreSsl/src/TlsEngine.cpp) (libSceLibreSsl) - nothing is checked on the console. A `NativeOwner::transfer` function on the socket, as [#12688](https://github.com/boykopovar/AnyPS5/pull/12688) installs and its `sceSsl` adapter calls, carries every engine transfer and decides blocking, timeouts and cancellation; its POSIX version ignores cancellation while waiting and its timed send blocks on macOS, where `send` ignores `MSG_DONTWAIT`. Without one, as on main, the engine uses the native socket: blocking sockets block, non-blocking ones return at once, and a timeout polls for readiness first, as a guest `recv` does. An expired timeout and `EINTR` give `SSL_ERROR_WANT_READ` or `SSL_ERROR_WANT_WRITE` with `errno` 35 and 4, as [bss_sock.c](https://github.com/libressl/openbsd/blob/2e2c612066aa993717528a0249c15c51128d61cb/src/lib/libcrypto/bio/bss_sock.c) does.

# libMozaSDK

## change [Exports]

- [Exports](../../../core/libs/prx/libMozaSDK/Export.cpp): the library's exports, signatures and behavior are unknown, so it exports only a throwing import-resolution placeholder. The library is absent from the PS5 3.20 export inventory that the other placeholder libraries come from, and its firmware source and version are not verified. PPSA01317 (01.710.000) lists `libMozaSDK.prx` as a needed module and library without shipping it and binds no import to it, so on Linux the loader stops before the title runs without a file of that name.

# libSceShaderTranscode_minimal

## change [Exports]

- [Exports](../../../core/libs/prx/libSceShaderTranscode_minimal/Export.cpp): the library's exports, signatures and behavior are unknown, so it exports only a throwing import-resolution placeholder. Final Fantasy Resonance (PPSA31544, 01.000.001) lists `libSceShaderTranscode_minimal.prx` as a needed library of `eboot.bin` and of its bundled `fakelib/libSceAgc.sprx` without shipping it and binds no import to it, so on Linux the loader stops before the title runs without a file of that name.

# libSceIcu

## change [LCID and POSIX locale mapping]

- [LCID and POSIX locale mapping](../../../core/libs/prx/libSceIcu/LocaleMap.cpp) is unverified on a console. `uprv_convertToPosix`, `uprv_convertToLCID` and `uprv_convertToLCIDPlatform` forward to the bundled ICU 78.1 `locmap.cpp`. `uprv_convertToLCIDPlatform` always returns 0. `uloc_getLCID` and `uloc_getLocaleForLCID` call ICU 78.1 [uloc.cpp](https://github.com/unicode-org/icu/blob/049e0d6a420629ac7db77256987d083a563287b5/icu4c/source/common/uloc.cpp#L2279-L2330); [ICU 68.2](https://github.com/unicode-org/icu/blob/84e1f26ea77152936e70d53178a816dbfbf69989/icu4c/source/common/uloc.cpp#L1985-L2054), whose names the NIDs carry, uses 157-byte buffers, so a longer locale ID may map differently. Table entries added or changed between ICU 68 and 78.1 may differ from the console. Their prototypes are not taken from a title.

# libSceIme

## change tracks a host composition

- [sceImeOpen](../../../core/libs/prx/libSceIme/Export.cpp) (libSceIme) tracks a host composition (SDL_TEXTEDITING, forwarded by [ImeTextInput](../../../core/libs/prx/libSceVideoOut/src/ImeTextInput.cpp)) and never delivers it to the title: the preedit is not in the text, the buffers, the text filter or the events, and the console's delivery of a preedit to a title (a text area of mode Preedit) is not measured. While a composition is active Enter and Escape only discard it, and Backspace, Delete, the arrow keys, Home, End and paste are ignored, assuming an input method takes those keys itself; no real input method was tried on any platform. Closes when: measured with a CJK input method on Linux and macOS

# libSceJobManager

## change [worker waits]

- Console behavior for [worker waits](../../../core/libs/prx/libSceJobManager/Export.cpp) is unverified. The owned original module stalls on the zero-spin, zero-persistence `worker_wait` fixture with native Linux host kernel services; the fallback wakes a spare worker and completes the child. The reference runner keeps this case selectable but excludes it from the shared-behavior parity suite.

# libSceJson2

## change [sce::Json::Parser::parse]

- [sce::Json::Parser::parse](../../../core/libs/prx/libSceJson2/Export.cpp) - null text with nonzero size throws; decimal overflow follows the configured real-conversion mode. Numeric-token validation, more complex parser allocation failures and cross-thread operation behavior remain incomplete. Parsing mutates the supplied destination, following `0x6940`, `0x6840` and `0x5d30`: failed arrays/objects retain admitted entries, strings append their decoded prefix, and incomplete scalar literals preserve the previous value. Existing collections retain their entries across later parses. Local tests cover nested parent links, duplicate-member failure, type transitions and actual allocator cleanup; the same contract passes the reference module. These checks do not establish allocator-failure equivalence or Linux guest execution.

## change [sce::Json::Parser file input]

- [sce::Json::Parser file input](../../../core/libs/prx/libSceJson2/Export.cpp) - allocator failures outside the file buffer and callback-read failure combinations remain incomplete. Buffer ownership and the read adapter follow `0x69c0` and `0x6b20`; local contract tests substitute the kernel file boundary and do not prove guest filesystem integration on Linux.

## change [sce::Json::Array storage and iterators]

- [sce::Json::Array storage and iterators](../../../core/libs/prx/libSceJson2/Export.cpp) - nested value-copy allocator failures, shared concurrent allocation-operation accounting and legacy parent binding remain incomplete. Header, sentinel, node and iterator allocation follow `0xb2d0`, `0xb410`, `0xb540`, `0xb6f0` and `0xb130`; local contract tests cover scalar/nested copies and partial ownership. Failed node allocation in `push_back` removes the existing last entry, following `0xb880`; this behavior is verified against the inspected module only. Circular traversal follows `0xb250` and `0xb290`; large advances reduce complete cycles without changing the resulting node. `front` on a partial header with no sentinel throws instead of dereferencing null. Full Linux execution is unverified.

## change [sce::Json::Object storage and assignment]

- [sce::Json::Object storage and assignment](../../../core/libs/prx/libSceJson2/Export.cpp) - legacy ownership, callback-bearing copies and concurrent operation accounting remain incomplete. Allocator-backed tree nodes can retain incomplete entries or a source count exceeding their live nodes after copy failure (`0xca40`, `0xe000`). Modern assignment (`0xd400`) preserves the original on initial allocation failure but can replace it with partial entries after later failures; self-assignment rebuilds the tree. Legacy insertion copies the pair directly. SDK 5 boundary tests do not establish cross-firmware compatibility. Erasure allocates nothing (`0xd350`). Missing-state iterator dereference throws if its temporary default iterator cannot be allocated; the reference can recurse. Full Linux execution remains unverified.

## change [sce::Json::Initializer resource admission]

- [sce::Json::Initializer resource admission](../../../core/libs/prx/libSceJson2/Export.cpp) - returned kernel setup/locking errors, recovery-callback termination and active-operation allocator-callback termination remain explicitly unsupported; concurrent/reentrant lifecycle and Linux integration remain unverified. Reference tests cover SDK 5/6 allocation failures, partial admission, null frees and retry; SDK 6 tests also reject duplicate initialization and inactive termination from allocate/notify/free callbacks while the context remains published. Seventeen host-boundary schedules verify mutex-construction errors/exceptions, balanced guest/attribute/mutex ownership and retry. Setup exceptions reclaim local resources before global rollback. The reference skips creation after attribute errors and ignores mutex-init/destroy results, potentially retaining unwritten handles; safely reproducing those states remains unverified.

# libSceLoginService

## change [sceLoginServiceInitialize, sceLoginServiceTerminate]

- [sceLoginServiceInitialize, sceLoginServiceTerminate](../../../core/libs/prx/libSceLoginService/Export.cpp) (libSceLoginService) - return success and track initialization state: AnyPS5 has no PSN login service. EA SPORTS FC 27 (PPSA34015) loads the module with `sceSysmoduleLoadModule(0xe3)` and calls `sceLoginServiceInitialize` with no arguments

# libSceNKWebKit

## change [WTF and WebCore value layouts]

- [WTF and WebCore value layouts](../../../core/libs/prx/libSceNKWebKit/src/WtfStringAbi.hpp) (libSceNKWebKit) - `WTF::String`, `StringImpl`, `StringView`, `CString`, `URL` and the WebCore geometry, transform and `Color` layouts follow the release 64-bit headers at the [pinned source](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WTF/wtf/text/StringImpl.h) and are pinned with `static_assert`; they are not tested against console binaries. `StringImpl::destroy`, atom and symbol strings and external buffers still throw, so a string whose last reference guest code drops terminates. `Expected<unsigned, HTMLIntegerParsingError>` follows the pinned `Expected.h`; its console ABI is unverified. The `MappedFileData` pointer-and-unsigned layout follows the pinned source, not a measured console object.

## change [WebCore viewport resolution]

- [WebCore viewport resolution](../../../core/libs/prx/libSceNKWebKit/src/WebCoreViewport.cpp) (libSceNKWebKit) - follows [ViewportArguments.cpp](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WebCore/dom/ViewportArguments.cpp#L47-L291) and its header (56-byte `ViewportArguments`, 36-byte `ViewportAttributes`, pinned with `static_assert`); not tested against a console module or caller. Upstream resolves device keywords with `int(value)`, undefined for NaN, infinities and values beyond `int`; here those pass through unresolved and finite values truncate as upstream. Upstream leaves the returned `ViewportAttributes` uninitialised ([line 192](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WebCore/dom/ViewportArguments.cpp#L192)); here it is zero-initialised.

## change [URL port filtering]

- [URL port filtering](../../../core/libs/prx/libSceNKWebKit/src/WtfString.cpp) (libSceNKWebKit) - `WTF::portAllowed` and `URLPort` adapt [URL.cpp](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WTF/wtf/URL.cpp#L952-L1051) and [URL::port](https://github.com/neonmodder123/PS5-WebKit-11.x/blob/80f77e94c63ee7202eec3d4b5b1a021dd89011ba/Source/WTF/wtf/URL.cpp#L158-L161) from the pinned PS5 11.x WebKit source. The blocked-port table, scheme exceptions for `ftp` (21, 22) and `file`, and port parsing via `parseInteger<uint16_t>` follow upstream semantics; unparseable ports yield `std::nullopt` in `URL::port()` and evaluate to allowed (`true`). Tested against synthetic `URL` layouts; physical console execution and Linux behavior are unverified.

# libSceNKWebKitRequirements

## change [zlib exports]

- [zlib exports](../../../core/libs/prx/libSceNKWebKitRequirements/Zlib.cpp) - console ABI, version and exact compressed bytes remain unverified. The named NIDs and upstream prototypes imply an LP64 112-byte stream; The host uses an explicit host-stream bridge. The backend is pinned upstream zlib 1.3.2, including gzip and automatic format detection. Bounds and compressed bytes can differ from older console versions. Host bookkeeping does not use guest `zalloc`; `uncompress` with a null length throws.

# libSceNet

## change [SO_DONTROUTE readback]

- [SO_DONTROUTE readback](../../../core/libs/prx/libSceNet/Export.cpp) follows FreeBSD 11.4's [sogetopt](https://github.com/freebsd/freebsd-src/blob/releng/11.4/sys/kern/uipc_socket.c#L2674-L2688): enabled returns 0x10, and output is truncated to the supplied length. PS5 results are unverified. On the host, off-link sends fail with `ENETUNREACH`.

## remove translate Windows WSAEMSGSIZE

## change [sceNetConnect to AF_UNSPEC]

- [sceNetConnect to AF_UNSPEC](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) dissolves a datagram association as FreeBSD 11.4's `udp_disconnect()` does, which resets the local address to the wildcard address and keeps the port. On Linux a socket bound to an explicit port keeps its local address as well (`127.0.0.1:<port>` stays `127.0.0.1:<port>`), because a bound socket cannot be bound again, and `sceNetGetsockname` reports that host address. One bound to port 0 is bound again to the wildcard address with the port it had

## change Windows sockets stay non-blocking and the library waits for readiness

- [sceNetSetsockopt](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) sets `SO_RCVTIMEO` and `SO_SNDTIMEO` as the host socket's timeouts. Blocking stream sends return the queued byte count on timeout, or `EAGAIN` when no bytes were queued.

## change [SO_REUSEADDR, SO_REUSEPORT and SO_BROADCAST readback]

- [SO_REUSEADDR, SO_REUSEPORT and SO_BROADCAST readback](../../../core/libs/prx/libSceNet/Export.cpp) follows FreeBSD 11.4 flag-bit and truncated-output conventions; direct libSceNet results on PS5 remain unmeasured. Reuse flags and accepted-socket inheritance share the kernel model verified through libkernel_sys on firmware 13.60 in [#10330](https://github.com/boykopovar/AnyPS5/pull/10330). Host reuse behavior uses the existing kernel mapping: separate native options. Null pointers retain libSceNet's EINVAL result.

## remove Winsock does not clear a socket's pending error

## change [MSG_DONTWAIT]

- [MSG_DONTWAIT](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) - console ordering between competing readers and writers is unmeasured. The per-call behavior follows FreeBSD 11.4's `soreceive_generic` and `sosend_generic` (`sys/kern/uipc_socket.c`); `0x80` is FreeBSD's flag value (`sys/sys/socket.h`). `MSG_DONTWAIT` and guest `SO_NBIO` return one host transfer's result. Blocking stream sends queue the whole buffer with one deadline and return progress after a timeout or host error. SSL uses this path through the native owner, retaining the socket, its mode and timeouts. Readiness waits poll at most every 10 ms for local close, so idle blocked operations wake periodically.

## change [MSG_NOSIGNAL]

- [MSG_NOSIGNAL](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) - `sceNetSend`, `sceNetSendto` and `sceNetSendmsg` accept `0x20000`, FreeBSD's `MSG_NOSIGNAL` (`sys/sys/socket.h`), which ProsperoTV (PPSA99003) passes on every phone-remote reply. Firmware 13.42's `libSceNet.sprx` adds `0x40020000` to the flags of every send and refuses no flag itself ([measured in an emulator](https://github.com/boykopovar/AnyPS5/pull/11037#issuecomment-6400759240)), so passing the flag changes nothing on the console. What `0x40000000` means and which flags the kernel refuses are unknown; other flags still fail with `EOPNOTSUPP` here. Host sends already pass `MSG_NOSIGNAL`, so a send on a stream whose write side is shut down fails with `EPIPE`. 35 of 53 local titles call `sceNetSend`/`sceNetSendto` directly from the executable (title libraries, function pointers, 2 tail jumps not read) with flags 0 at 86 sites, 0x80 at 10, non-constant at 2.

## change on a datagram socket with no local address wait on Windows and macOS

- [sceNetRecv, sceNetRecvfrom and sceNetRecvmsg](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) on a datagram socket with no local address wait on macOS until a bind, connect or send gives it one, checking the host socket every 10 ms. FreeBSD 11.4's `soreceive_dgram` waits for a datagram (`sys/kern/uipc_socket.c`); the macOS host receive waits too, but a receive-side `shutdown` does not wake it. A non-blocking socket fails with `EAGAIN` at once, and the receive timeout ends the wait with `EAGAIN`; when the address comes first, the call waits for a datagram only for what is left of the timeout. A `sceNetShutdown` of the receive side ends the wait and the receive returns 0, and a zero-length receive returns 0 without waiting, as `soreceive_dgram` does when the socket can't receive more or nothing was asked for. An abort or close ends the wait, and the host receive then fails as it did before

## change [sceNetResolverStartNtoa,

- [sceNetResolverStartNtoa, sceNetResolverStartNtoa6 and their multiple-record variants](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) - the console's result for an unreadable hostname is unmeasured. A failed guest read returns `EFAULT` where the raw read could crash the host. The read is capped at the host's `NI_MAXHOST` including the terminator (1025 bytes on glibc and macOS), a host limit with no console measurement. A name longer than 1024 bytes now returns `ENAMETOOLONG` (`0x8041013F`) before the host resolver, which previously failed with `0x804101E1`.

# libSceNetCtl

## change [sceNetCtlGetIfStat](../../../core/libs/prx/libSceNetCtl/Export.cpp) (libSceNetCtl) - the signature

- [sceNetCtlGetIfStat](../../../core/libs/prx/libSceNetCtl/Export.cpp) (libSceNetCtl) - the signature and 56-byte layout come from PPSA09030's call site and SharpProspero's `SceNetCtlIfStat`; the device kind is always 0, the byte counters are the host's totals over its up non-loopback interfaces (Linux: every up non-loopback AF_PACKET interface; other hosts throw) (not "since cleared"), and the not-connected result is assumed to match `sceNetCtlGetState`

## change [sceNetCtlGetInfoV6]

- [sceNetCtlGetInfoV6](../../../core/libs/prx/libSceNetCtl/Export.cpp) (libSceNetCtl, NID `Jy1EO5GdlcM`) - imported by PPSA08587. `(int code, SceNetCtlInfoV6* info)` with codes 1-5 comes from [SharpProspero](https://github.com/SvenGDK/SharpProspero) `NetCtl.cs`, source unknown. The 13.42 module (`0x4240`) checks initialisation, then the pointer (`0x80412107`), then sends the code to the network service (IPC `0xcd0`/`0x20018`) with no local range check, so `INVALID_CODE` outside 1-5 is this host's choice, the service's answer unknown; those two answers match it. Its 256-byte union takes a member at offset zero, rest untouched: a 46-byte NUL-terminated address string, prefix byte at 46. Codes 1 and 2 answer the host: the global address and the link-local of the same up non-loopback interface (else the first link-local), netmask bits as prefix; a missing kind is `NOT_CONNECTED`. Codes 3-5 (route, DNS) throw, console answer unknown

## change sums the byte counters for up, non-loopback host interfaces

- [sceNetCtlGetIfStat](../../../core/libs/prx/libSceNetCtl/Export.cpp) (libSceNetCtl) sums the byte counters for up, non-loopback host interfaces on Linux and macOS. The result is reduced to the low 32 bits, so totals wrap every 4 GiB; this is a host-network approximation, not a measurement of the console's interface counters

## remove [Host interface cache]

# libSceLibcInternal

## change [std::__sce_v2::_Thrd_sleep_for]

- [std::__sce_v2::_Thrd_sleep_for](../../../core/libs/prx/libSceLibcInternal/RelativeSleep.cpp) (libSceLibcInternal) - Sony module behavior, guest cancellation and signal interruption are unverified. The void return, millisecond unit and zero-duration yield follow Microsoft STL [sharedmutex.cpp](https://github.com/microsoft/STL/blob/ca6b46463662934a2379d2e1c1a57c9103e820a6/stl/src/sharedmutex.cpp). The mangled `Em` parameter is the guest's 64-bit unsigned long. Positive waits sleep in chunks of at most one day to avoid overflowing host duration arithmetic, through the host standard library.

## remove on Windows pins its stack writable

## change [__std_atomic_wait_get_deadline

- [__std_atomic_wait_get_deadline, __std_atomic_wait_get_remaining_timeout](../../../core/libs/prx/libSceLibcInternal/AtomicWaitDeadline.cpp) (libSceLibcInternal) - the PS5 ABI and results are unmeasured. The argument, the no-deadline and no-timeout values and the ten-day cap follow [Microsoft STL](https://github.com/microsoft/STL/blob/e1ed302683e5e822f663fbb0f44cee7e9ddc6af0/stl/src/atomic_wait.cpp#L181-L209). The host clock is `CLOCK_MONOTONIC` in milliseconds; the console clock and its epoch are unverified, and a POSIX clock query failure throws. The remaining timeout returns 64 bits because `unsigned long` is 64 bits in the PS5 ABI, against 32 bits in that source; every value fits in 32 bits

## change [fdopendir](

- [fdopendir](../../../core/libs/prx/libSceLibcInternal/Directory.cpp) (libSceLibcInternal) follows FreeBSD 11's [`fdopendir`](https://github.com/freebsd/freebsd-src/blob/release/11.0.0/lib/libc/gen/opendir.c#L67-L74): it sets `FD_CLOEXEC` on the descriptor first, and the stream starts at the descriptor's current position instead of the first entry. The stream skips the entries the descriptor's cursor (`lseek` or `getdirentries`) has passed, which assumes that the descriptor and the stream list a directory in the same host order. As in FreeBSD, a descriptor that is not open fails with `EBADF`, one that is not a directory with `ENOTDIR` (both leave it open, and `FD_CLOEXEC` stays set on the latter), and `closedir` closes it

# libScePosixForWebKit

## change [mkstemp](

- [mkstemp](../../../core/libs/prx/libScePosixForWebKit/TemporaryFile.cpp) and [isatty](../../../core/libs/prx/libScePosixForWebKit/Filesystem.cpp) (libScePosixForWebKit) follow FreeBSD's [temporary-file API](https://github.com/freebsd/freebsd-src/blob/stable/9/lib/libc/stdio/mktemp.c) and [terminal check](https://github.com/freebsd/freebsd-src/blob/stable/9/lib/libc/gen/isatty.c), without console verification. `mkstemp` replaces all trailing `X` characters, accepts a fixed name, and creates files through the guest path resolver with exclusive read/write access and mode 0600. `isatty` returns `ENOTTY` for files, pipes and guest sockets and `EBADF` for closed descriptors.

## change [arc4random, arc4random_uniform]

- [arc4random, arc4random_uniform](../../../core/libs/prx/libScePosixForWebKit/Export.cpp) (libScePosixForWebKit) - `arc4random` returns four bytes of host OS entropy (`getentropy`), as `arc4random_buf` does, uniform over the 32-bit range like FreeBSD 11.4's RC4 keystream in [arc4random.c](https://github.com/freebsd/freebsd-src/blob/8c639945a44588f6cfdddfb057bb5aad88735da0/lib/libc/gen/arc4random.c). `arc4random_uniform(upper_bound)` returns a uniformly distributed value in `[0, upper_bound)` via rejection sampling over `arc4random`, returning `0` for upper bounds of 0 and 1 without drawing entropy. The console's generator and its reseeding are unknown; `arc4random_stir` and `arc4random_addrandom` are not in the module's export set and are absent

## change [pthread_setname_np]

- [pthread_setname_np](../../../core/libs/prx/libScePosixForWebKit/Export.cpp) (libScePosixForWebKit) stores the guest thread name in libkernel's thread object, so `pthread_getname_np` returns it, and follows libkernel's `pthread_rename_np`: `EINVAL` (22) for a null thread or name, `ENAMETOOLONG` (63) from 32 bytes on, `0` otherwise, with the name truncated to 31 bytes when read back. It does not apply the job affinity that `scePthreadRename` sets, because those helpers are private to libkernel; the console's exact error numbers for this module are unverified

# libSceSaveData.native

## remove [sceSaveDataRestoreBackupData, sceSaveDataUmountWithBackup]

# libSceSysmodule

## remove because `VirtualQuery` on a large image section is slow

# libSceSystemService

## change [sceSystemServiceLaunchWebBrowser host backends]

- [sceSystemServiceLaunchWebBrowser host backends](../../../core/libs/prx/libSceSystemService/HostUrlConfirmation.cpp): the call does not observe what the opener does after it starts, so an opener that fails later still reports success. The macOS `open` backend and the macOS confirmation box are not run, only the Linux backend is; the macOS box is shown from the calling guest thread by dispatching to the main queue, which blocks if the main thread never services it. Where X11 has no display, SDL shows the box through its Wayland backend, which runs `zenity` and does not read `WAYLAND_DISPLAY`: GTK then reaches the compositor through the default socket under `XDG_RUNTIME_DIR`. Without `zenity`, or with no compositor it can reach, there is no box, so `ask` opens nothing.

## change `auto` reads the host language through

- [sceSystemServiceParamGetInt](../../../core/libs/prx/libSceSystemService/Export.cpp) (libSceSystemService) - `auto` reads the host language through `LC_ALL`, `LC_MESSAGES`, `LANG` and `LANGUAGE` on Linux and `CFLocaleCopyPreferredLanguages` on macOS. Only the Linux source has run, with injected and real environments and no non-English host; the macOS source is not built or run. The resolver is inline, so a library that carries its own copy resolves the host again and can print its own fallback line; its answer is the same.

## change [sceSystemServiceLoadExec]

- [sceSystemServiceLoadExec](../../../core/libs/prx/libSceSystemService/Export.cpp) (libSceSystemService) - besides `"exit"`, it starts the title's own `/app0/eboot.bin` or another executable under `/app0` that the relinker converted with `--executable`, which is looked up beside the running one (`/app0/picker/picker.bin` as `picker.picker.bin` with the running executable's extension). The main executable is the one `APS5_EBOOT` names, which the first call sets to its own path. After the guest shutdown the old process ends without running guest exit handlers or host destructors; as during `exit`, a guest thread that calls a library the shutdown has stopped waits for the end instead of unwinding. `"exit"` ends the process after the host shutdown without running the title's `atexit` and `__cxa_atexit` handlers, since the console's shell closes the title instead; a line the title writes just before through its own thread, such as a forwarded standard error line, may not be printed. [VLC for PS5](https://github.com/ZiZc3/VLC/blob/86bb7d474a303f62bb3c2fc12f728db4846085b8/src/platform_ps5.c#L565-L571) (PPSA85300) relaunches itself with no arguments; RetroArch (PPSA99169) starts its frontend picker with `{"", NULL}`, and the picker starts `eboot.bin` with `{"--ps5-mode=retroarch", NULL}` or `/app0/es-de/es-de.bin` ([picker.cpp](https://github.com/mihawk-99/PS5_RetroArch/blob/bead80725cc11e3c5c65bd9424b0a4494ae36d45/frontends/picker/picker.cpp#L444-L446)), so the list holds only arguments. A list with a first entry becomes the whole guest `argv`, with no program name in front ([LoadExec.cpp](../../../core/libs/prx/libSceSystemService/LoadExec.cpp)): a [PS5 RetroArch console transcript](https://github.com/mihawk-99/PS5_RetroArch/blob/bead80725cc11e3c5c65bd9424b0a4494ae36d45/evidence/loadexec-second-image/relaunch-test.jsonl) records a restart with one argument entering with `argc=1`, `argv[0]="--ps5-relaunch=1"`, and a launch from the home screen with `argc=1`, `argv[0]=""` ([relaunch_ps5.cpp](https://github.com/mihawk-99/PS5_RetroArch/blob/bead80725cc11e3c5c65bd9424b0a4494ae36d45/src/relaunch_ps5.cpp#L161-L164)). For such a list Linux replaces the process with `fexecve`, and macOS with `posix_spawn` and `POSIX_SPAWN_SETEXEC`: the PID and the standard streams stay, the other descriptors are closed and the working directory becomes the executable's. A null list or one without a first entry keeps the earlier launch: the new executable gets only its own path as its command line (`execv`), so its `argv[0]` is the host path, and the old process ends without waiting for it. What the console passes for such a list is not known, nor are its argument limits and error codes. Paths outside `/app0` and unconverted executables throw

# libSceUsbStorage

## change [the device-info values]

- [the device-info values](../../../core/libs/prx/libSceUsbStorage/Export.cpp) (libSceUsbStorage) - which strings and which size the console reports is unknown. The volume size is the capacity of the mounted file system, not of the partition; the vendor and product are the SCSI inquiry strings (sysfs `vendor` and `model`) without trailing spaces, and the serial number is the USB one, empty when the device has none. A string longer than 255 bytes throws. Closes when: measured on a PS5

## change [the map requests]

- [the map requests](../../../core/libs/prx/libSceUsbStorage/Export.cpp) (libSceUsbStorage) - `sceUsbStorageRequestMap` and `sceUsbStorageRequestMapWSB` follow [shadPS4](https://github.com/shadps4-emu/shadPS4/blob/f68923fe807f657348e6719ce658bcbd0a2b1c72/src/core/libraries/usbd/usbstorage.cpp#L245-L279): the mount point is `/mnt/usb<id>` followed by the requested directory (the device root for a null or empty one), the last argument receives 0 and null outputs are skipped. The directory must exist on the device; a missing one, a `.` or `..` component, a backslash, a mount point longer than 127 bytes, a second map of the same host directory, nonzero flags or volume size, and a nonzero fourth `RequestMapWSB` argument throw, as their answers are unknown. Two names for one host directory, by letter case on a case-insensitive file system or through a symbolic link, count as the same directory. Unlike shadPS4, a directory that starts with `/mnt/usb` is not returned unchanged. The mapping limit SharpProspero names (0x80f40015) is not enforced. Closes when: measured on a PS5

# libSceUsbd

## change [libSceUsbd transfers, kernel drivers and host access]

- [libSceUsbd transfers, kernel drivers and host access](../../../core/libs/prx/libSceUsbd/Export.cpp) (libSceUsbd) - a submitted transfer is copied into a host transfer whose completion copies the status, actual length and iso packet results back and then calls the title's callback from event handling; transfer flags other than short-not-ok and add-zero-packet throw. `sceUsbdAttachKernelDriver` returns 0 as FreeBSD's stub does, `sceUsbdCheckConnected` reports a device gone when reading its configuration fails with `LIBUSB_ERROR_NO_DEVICE` (FreeBSD asks the kernel directly). When the host has no USB access, initialization keeps the empty device list and event handling waits for its timeout. The transfer layout, the argument lists, the error codes and isochronous transfers are unverified on PS5

## change [sceUsbdGetConfiguration,

- [sceUsbdGetConfiguration, sceUsbdGetConfigDescriptorByValue, sceUsbdGetDescriptor, sceUsbdGetStringDescriptorAscii](../../../core/libs/prx/libSceUsbd/Export.cpp) (libSceUsbd) - not measured on a console; they follow FreeBSD 11.4 ([libusb10_desc.c](https://github.com/freebsd/freebsd-src/blob/d106002967eff712894ab8b5337bbbff106ce5e0/lib/libusb/libusb10_desc.c), [libusb20.c](https://github.com/freebsd/freebsd-src/blob/d106002967eff712894ab8b5337bbbff106ce5e0/lib/libusb/libusb20.c)). The configuration and descriptor queries return host libusb errors. `sceUsbdGetStringDescriptorAscii` rebuilds `libusb20_dev_req_string_simple_sync` with only its 255-byte read. Unlike the host `libusb_get_string_descriptor_ascii` it accepts index 0, drops non-printable characters and `<>` instead of writing `?`, and fails with `0x802400FF`. Closes when: measured on a PS5

## remove on an endpoint of a mouse or keyboard HID collection

## change [sceUsbdSetInterfaceAltSetting, sceUsbdClearHalt, sceUsbdDetachKernelDriver]

- [sceUsbdSetInterfaceAltSetting, sceUsbdClearHalt, sceUsbdDetachKernelDriver](../../../core/libs/prx/libSceUsbd/Export.cpp) (libSceUsbd) - not measured on a console; they follow FreeBSD 11.4 [libusb10.c](https://github.com/freebsd/freebsd-src/blob/d106002967eff712894ab8b5337bbbff106ce5e0/lib/libusb/libusb10.c) over the host libusb. `sceUsbdSetInterfaceAltSetting` checks the interface range and this library's record of claimed interfaces, and returns `0x802400FF` for any other failure; it throws while the device has transfers in flight, which FreeBSD cancels first. `sceUsbdClearHalt` returns 0, or `0x802400FF` for an endpoint the host does not find; FreeBSD ignores the result of the clear itself, so the host's other errors throw, and so does a null handle, which FreeBSD dereferences. `sceUsbdDetachKernelDriver` returns `0x802400FF` for any failure. Closes when: measured on a PS5

# libcairo

## change Tested on Windows and Linux sanitizers

- [FontOptions.cpp](../../../core/libs/prx/libcairo/FontOptions.cpp) implements eight font-option lifecycle, antialias and hint-setting helpers with Cairo-compatible owned state and a protected nil object. Tested on Linux sanitizers.

# libcurl

## change [Socket ownership]

- [Socket ownership](../../../core/libs/prx/libcurl/src/CurlSockets.cpp) - console callback ABI and error behavior remain unverified. Borrowed descriptors use kernel-owned duplicates; callback code and close DATA must outlive pooled connections. Unix address reporting retains the kernel unnamed-pair layout. Native mode transitions follow [nonblock.c](https://github.com/curl/curl/blob/801bd5138ce31aa0d906fa4e2eabfc599d74e793/lib/nonblock.c#L43-L89); resolver removal follows [asyn-thread.c](https://github.com/curl/curl/blob/801bd5138ce31aa0d906fa4e2eabfc599d74e793/lib/asyn-thread.c#L380-L419). Virtual extra descriptors and failed descriptor leases throw. Closes when: guest descriptor waits integrate with native curl wakeups, lease failures have verified curl results, and console socket/address behavior is measured.

## change [Transfer scope]

- [Transfer scope](../../../core/libs/prx/libcurl/Export.cpp) - HTTP/HTTPS transfers, HSTS callbacks, disabled protocol callbacks and asynchronous native writes into guest buffers remain unverified. File URLs use the host filesystem rather than a guest path namespace. Verbose bytes use guest fwrite; the built-in progress meter writes the native stream underlying STDERR, without guest FileStream state updates. The standalone harness substitutes guest stdio operations and does not verify arena protection or full libc integration.

# libs

## remove [GuestKernelSys.cpp]

# libScePlayerSelectionDialog

## change [libScePlayerSelectionDialog]

- [libScePlayerSelectionDialog](../../../core/libs/prx/libScePlayerSelectionDialog/Export.cpp) - shows no selection UI and immediately reports cancellation. Account discovery, selection and result delivery are unimplemented. Tests cover lifecycle termination.

# libSceRtc

## change [Local time beyond the host's range]

- [Local time beyond the host's range](../../../core/libs/prx/libSceRtc/Export.cpp) (libSceRtc) - when the host cannot convert an instant to local time, the zone offset is taken from the same instant moved by whole 400-year Gregorian cycles into the host's range, which keeps a POSIX `TZ` rule's offset; a zone with historical transitions gets its current rule there, not the console's offset, which is not measured outside the probe's -03:00 zone

# libSceRudp

## change [Unwritable outputs]

- [Unwritable outputs](../../../core/libs/prx/libSceRudp/Export.cpp) (libSceRudp) - the console's error and its precedence for an output it cannot write, or an input it cannot read, are not measured. As a host-safety fallback, `sceRudpGetStatus`, `sceRudpGetContextStatus`, `sceRudpCreateContext`, `sceRudpGetOption`, `sceRudpGetMaxSegmentSize` and `sceRudpGetContextBufferStatus` return `0x80770004`, their null-output code, after their other checks, preserving caller `errno`; `sceRudpCreateContext` then creates no context and keeps the next id. `sceRudpSetOption` returns it for an unreadable value. `sceRudpGetLocalInfo` returns it at the first failed access, in the order `socketId`, `vport`, `muxMode`, `addrLen` read, `addr`, `addrLen` write, keeping earlier writes. A failed copy can leave part of an output written.

# libSceNgs2.native

## change [NGS2 sampler common voice state]

- [NGS2 sampler common voice state](../../../core/libs/prx/libSceNgs2.native/src/Voice.cpp) (libSceNgs2) - PPSA03311 polls streamed sampler voices with an eight-byte output. The short query copies the common fields from the same state used by the full sampler query. Short-buffer behaviour for valid sampler voices remains unmeasured on PS4 hardware.
