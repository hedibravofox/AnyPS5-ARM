# Project technical debt

Entries about one library or component are in [debt](debt/), one file per library or component, under the same sections as this page. Entries that belong to none stay here.

### Build

- macOS bundles get a patched MoltenVK ([moltenvk_patches.py](../../tools/macos/moltenvk_patches.py)): `MVKDevice::encodeGPUAddressableBuffers` returns at once instead of adding every buffer-device-address buffer to each encoder whose pipeline uses buffer device addresses, which cost up to 2.7 ms per encoder under Rosetta with the driver's thousands of host imports. It relies on MoltenVK 1.4 keeping its allocations resident through an `MTLResidencySet`. The bundle launcher also turns on asynchronous MoltenVK submissions (`MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=0`) only for a patched MoltenVK: unpatched, the loop raced the driver freeing finished batches' buffers and the device was lost with an invalid resource. Remove both when MoltenVK skips that loop itself, or when the driver needs far fewer addressable buffers.
- On macOS a sampled block-compressed texture is never copied on the GPU from the uncompressed storage image a compute pass wrote it through (`Texture::CanBlockCopyFrom`): MoltenVK's `vkCmdCopyImage` from the block-sized uint image into the BC image returned stale blocks after the storage image was written again (`agc_driver_bc_block_copy`), so such a surface takes the store-and-upload path.
- Building on Windows requires a specific version of mingw - MinGW-w64 GCC 15.2.0 (`winlibs-gcc15`, `x86_64-ucrt-posix-seh`)
- Even compiled prx libraries on Windows require nearby (static linking of these dependencies causes conflicts):
  - libgcc_s_seh-1.dll
  - libstdc++-6.dll
  - libwinpthread-1.dll

### Silent stubs

Throughout the project, every function at every stage either **does exactly what it's supposed to or throws an exception**. Everywhere... except:

### Unknown function info

- AudioIn and NpSessionSignaling exports added without an implementation have assumed signatures
- `sceNetCtlGetIfStat` signature and 56-byte layout come from PPSA09030's call site and SharpProspero's `SceNetCtlIfStat`; the device kind is always 0, the byte counters are the host's totals over its up non-loopback hardware interfaces (not "since cleared"), and the not-connected result is assumed to match `sceNetCtlGetState`
- Font, Http2, Net, Ssl, SystemService and libkernel exports imported by PPSA12544 and added without an implementation have unknown signatures
- The Share, NpTrophy2, NpEntitlementAccess and WebBrowserDialog exports imported by PPSA12544's Unity plugins and added without an implementation have unknown signatures
- Acm, GameLiveStreaming, Net, NpEntitlementAccess, VoiceQoS, WebBrowserDialog and libkernel exports imported by PPSA14632 and added without an implementation are declared without parameters; of the VoiceQoS ones only those still throwing remain so

### Functional

- The [translator](../../tools/translator/src/Main.cpp) limits LLVM's region splitting through its hidden option `grow-region-complexity-budget`. An LLVM release may rename or remove it; translation then stops with an error. The threshold of 3,000,000 live-in values and the budget of 1,000 were chosen from one shard of one game and checked on three more shards of it, so they may be wrong for other titles
- The [translator](../../tools/translator/src/Lifter.cpp) reads a jump table without a provable bound until an entry is no plausible target, so it can take entries of the next table. Code at such an entry may start inside an instruction; it is translated although no known path reaches it
- The [translator](../../tools/translator/src/Lifter.cpp) sends a guest call's unwind edge only to the landing pad its call-site record names. If the guest unwinder resumes that frame at any other address, the edge leaves through the runtime lookup, which stops with an error for an address that is no function entry. A function's landing pads and its entry are still cases of its shared dispatch for indirect jumps without a proven table, so such a function is still one loop for LLVM
- The [translator](../../tools/translator/src/LiftX87.cpp) keeps no x87 tag word and no instruction or data pointers: `fnstenv` and `fxsave` report every register empty and the pointers as zero, and `fldenv` and `fxrstor` ignore them. Unmasked x87 and SSE exceptions never trap, so a guest that unmasks one and raises it, or restores a pending one with `fesetenv` or `feupdateenv`, gets no SIGFPE. Guest code that reads the tags to see which registers hold values, or relies on floating-point traps, sees a different machine. [fenv_smoke.c](../../tools/translator/tests/fenv_smoke.c) checks only the control and status words, TOP and MXCSR
- The [translator](../../tools/translator/src/LiftMmx.cpp) keeps MMX values in the x87 registers' slots with a mark. MMX code that reads an x87 value gets its mantissa, rounded to a double's precision. x87 code that reads an MMX value takes its 64 bits as a double, where hardware gives a NaN or an infinity, and an `fxch` or `fst` of such a register drops the mark.
- The [translator](../../tools/translator/src/Lifter.cpp) names a linked guest module after the file name its ELF records from its build (its original file name, or its `DT_SONAME`), and the [runtime](../../tools/translator/runtime/Runtime.cpp) compares that with the names other modules need and the paths the title loads. A module that a title ships under another name is never started. Two threads that start two modules which need each other wait for each other forever
- The [translator runtime](../../tools/translator/runtime/Runtime.cpp) gives a raised exception to a thread in translated code at its next loop head or host call. An innermost loop with a constant step has no check, so a long one delays the handler until it ends, and a wait loop that counts down is delayed the same way unless it holds a `pause`. An exception handler that leaves by `longjmp` or moves `rip` or `rsp` ends the process. A fault inside translated code has no guest registers to give.
- The [translator](../../tools/translator/src/Lifter.cpp) keeps arithmetic flags inside each function, so a function that `setcontext` or `sigreturn` starts does not see the context's `mc_rflags`, and `getcontext` saves flags that are not the caller's.
- A title's own unwinder, translated by the [translator](../../tools/translator/src/Lifter.cpp), stops at a host function that called back into guest code, such as `qsort`: it finds no frame information there and treats the exception as uncaught. The engine's unwinder continues past it.
- The [translator](../../tools/translator/src/RoutineTables.cpp) finds routine tables with 16-byte entries of {code offset, code size, metadata offset, metadata size}, at least 16 routines, 32-byte alignment and `int3` padding. Other V8 versions use other layouts; their routines are not translated, and calling one ends the program with "call into untranslated guest code".
- Controller haptic PCM drives Xbox-style motor rumble from its per-channel RMS (large/small motor, scale 2x, below 0.01 ignored, 80 ms hold); the mapping approximates waveform energy and is not measured against console hardware
- [Cancellation coverage](ARCHITECTURE.md#thread-cancellation) checks deferred request handling and recovery, not full asynchronous support or console ABI compatibility. Cancellation during file/socket I/O, sleep interruption, cancellation versus exit/detach, condition signal conservation under cancellation, and safe rejection of non-null invalid or reclaimed thread handles remain unverified. No console title or homebrew establishes the cleanup NIDs or buffer layout. Accepted asynchronous mode currently has no diagnostic for its deferred behavior.
- `--to-intel` guest module trampolines are covered only by a synthetic relinker test; no game title has been verified with them on Linux or Windows.

### Translator: FEX instruction tests that fail

[run_fex_asm.py](../../tools/translator/tests/run_fex_asm.py) runs the integer, flags, SSE and X87_F64 folders of FEX's instruction tests (1390 tests). The 45 below fail; the runner reads this list, and stops with an error when a test outside it fails or a test in it passes.

- 5 not translated, `xsave`: `Secondary/xsave/xsave.asm`, `Secondary/xsave/xsave_avx.asm`, `Secondary/xsave/xsave_avx_x87.asm`, `Secondary/xsave/xsave_sse.asm`, `Secondary/xsave/xsave_x87.asm`
- 7 not translated, `mov` to or from a segment register: `Primary/Primary_8C.asm`, `Primary/Primary_8C_2.asm`, `PrimaryGroup/5_FF_05.asm`, `PrimaryGroup/5_FF_05_03_o32.asm`, `PrimaryGroup/5_FF_05_03_o32_imm.asm`, `PrimaryGroup/5_FF_05_03_o64.asm`, `PrimaryGroup/5_FF_05_03_o64_imm.asm`
- 7 not translated, 16-bit `push`, `pushf` and `enter`: `Primary/Primary_50_2.asm`, `Primary/Primary_68.asm`, `Primary/Primary_6A_2.asm`, `Primary/Primary_9C.asm`, `Primary/Primary_9D.asm`, `Primary/Primary_C8_o16.asm`, `PrimaryGroup/5_FF_06.asm`
- 3 not translated, `fnsave` and `fbld`: `X87_F64/DD_04_2_F64.asm`, `X87_F64/DD_04_F64.asm`, `X87_F64/DF_04_F64.asm`
- 6 not translated, `iretq`, `rdpid`, `sgdt`, `sldt`, `smsw`, `syscall`: `Primary/Primary_CF.asm`, `Secondary/06_XX_00.asm`, `Secondary/07_XX_00.asm`, `Secondary/07_XX_04.asm`, `Secondary/09_F3_07.asm`, `TwoByte/0F_02.asm`
- 1 not translated, an instruction `llvm-mc` does not disassemble: `Secondary/Prefetch.asm`
- 11 the translated test ends with signal 11, cause not diagnosed: `Displacement_Encoding.asm`, `MemoryData.asm`, `Primary/Primary_A0.asm`, `Primary/Primary_A2.asm`, `Primary/Primary_A6_REP_addrmod.asm`, `Primary/Primary_A6_addrmod.asm`, `Primary/Primary_AE_addrmod.asm`, `Primary/Primary_E8.asm`, `Primary/Primary_E9.asm`, `X87_F64/FXAM_Push_2_F64.asm`, `X87_F64/FXAM_Push_F64.asm`
- 5 wrong register values, cause not diagnosed: `Flags/Shift.asm`, `Primary/Primary_C9_o16.asm`, `TwoByte/0F_8B_16.asm`, `X87_F64/D9_F0_02_F64.asm`, `fld.asm`
