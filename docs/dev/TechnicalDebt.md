# Project technical debt

Entries about one library or component are in [debt](debt/), one file per library or component, under the same sections as this page. Entries that belong to none stay here. An entry is limited to 1000 characters; a longer one is reported as a `debt-length` warning ([CONTRIBUTING](../../CONTRIBUTING.md#documentation)). An entry may end with `Closes when:` and the measurement, title or test that would close it, such as `Closes when: measured on a PS5`, so the entries a contributor can re-check are found by searching for it. It may also end with `Labels:` and labels that replace what [`tools/debt_report.py`](../../tools/debt_report.py) infers for that family: `console`, `firmware`, `gpu`, `title` or `code` for what would close it, `no-test` or `tested`, and `windows`, `macos` or `linux`.

Pass `--label` more than once to find entries with all the requested labels. For example,
`python3 tools/debt_report.py libkernel --label macos --label no-test --json` selects entries labeled `macos` and
`no-test`. A `Labels:` trailer can override an inferred label. Name matches include tokens in test comments,
so the output alone cannot establish whether a test exercises the behavior.

#### Fragments

A pull request does not edit the debt files to add, change or remove entries. It adds its own fragment, `docs/dev/debt/changes/<branch>.md`, with a `# <name>` line per debt file (`TechnicalDebt` for this page) and these operations under it:

  ```markdown
  # libc

  ## add Silent stubs

  - [sceFoo](../../../core/libs/prx/libc/Export.cpp) (libc) - returns 0 without reading its argument

  ## change [sceBar]

  - [sceBar](../../../core/libs/prx/libc/Export.cpp) (libc) - clears the pool, as the 4.03 module does

  ## remove [sceBaz]
  ```

`add` puts entries after the last entry of that `###` section that links the same file, or at the end of the section, creating it if needed. `change` and `remove` name text that occurs in exactly one entry of the file, usually its link; table rows count as entries. Links are written exactly as they will appear in the target debt file: relative links resolve from `docs/dev/debt/<name>.md` (or `docs/dev/TechnicalDebt.md` for `# TechnicalDebt`), not from the fragment path under `docs/dev/debt/changes/`. [`tools/debt_fold.py`](../../tools/debt_fold.py) `--show <name>` prints a debt file with the pending fragments applied and `--check` validates them, as the Conventions check does. Without options it applies every fragment and deletes it, and it refuses two fragments that change the same entry. Headings and text outside entries are still edited in place.

### Build

- macOS bundles get a patched MoltenVK ([moltenvk_patches.py](../../tools/macos/moltenvk_patches.py)): `MVKDevice::encodeGPUAddressableBuffers` returns at once instead of adding every buffer-device-address buffer to each encoder whose pipeline uses buffer device addresses, which cost up to 2.7 ms per encoder under Rosetta with the driver's thousands of host imports. It relies on MoltenVK 1.4 keeping its allocations resident through an `MTLResidencySet`. The bundle launcher also turns on asynchronous MoltenVK submissions (`MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=0`) only for a patched MoltenVK: unpatched, the loop raced the driver freeing finished batches' buffers and the device was lost with an invalid resource. Remove both when MoltenVK skips that loop itself, or when the driver needs far fewer addressable buffers.
- On macOS a sampled block-compressed texture is never copied on the GPU from the uncompressed storage image a compute pass wrote it through (`Texture::CanBlockCopyFrom`): MoltenVK's `vkCmdCopyImage` from the block-sized uint image into the BC image returned stale blocks after the storage image was written again (`agc_driver_bc_block_copy`), so such a surface takes the store-and-upload path.

### Silent stubs

Throughout the project, every function at every stage either **does exactly what it's supposed to or throws an exception**. The exceptions are listed under **Silent stubs** in each library's file in [debt](debt/).

### Unknown function info

- AudioIn and NpSessionSignaling exports added without an implementation have assumed signatures
- Font, Http2, Net, Ssl, SystemService and libkernel exports imported by PPSA12544 and added without an implementation have unknown signatures
- The Share, NpTrophy2, NpEntitlementAccess and WebBrowserDialog exports imported by PPSA12544's Unity plugins and added without an implementation have unknown signatures
- Acm, GameLiveStreaming, Net, NpEntitlementAccess, VoiceQoS, WebBrowserDialog and libkernel exports imported by PPSA14632 and added without an implementation are declared without parameters; of the VoiceQoS ones only those still throwing remain so

### Functional

- The [translator](../../tools/translator/src/Main.cpp) limits LLVM's region splitting through its hidden option `grow-region-complexity-budget`. An LLVM release may rename or remove it; translation then stops with an error. The threshold of 3,000,000 live-in values and the budget of 1,000 were chosen from one shard of one game and checked on three more shards of it, so they may be wrong for other titles
- The [translator](../../tools/translator/src/Lifter.cpp) reads a jump table without a provable bound until an entry is no plausible target, so it can take entries of the next table. Code at such an entry may start inside an instruction; it is translated although no known path reaches it
- The [translator](../../tools/translator/src/Lifter.cpp) sends a guest call's unwind edge only to the landing pad its call-site record names. If the guest unwinder resumes that frame at any other address, the edge leaves through the runtime lookup, which stops with an error for an address that is no function entry. A function's landing pads and its entry are still cases of its shared dispatch for indirect jumps without a proven table, so such a function is still one loop for LLVM
- Controller haptic PCM that no controller sound card plays (a DualSense over Bluetooth, or any other controller) drives motor rumble from its per-channel RMS (large/small motor, scale 2x, below 0.01 ignored, 80 ms hold); the mapping approximates waveform energy and is not measured against console hardware
- [Cancellation coverage](ARCHITECTURE.md#thread-cancellation) checks deferred request handling and recovery, not full asynchronous support or console ABI compatibility. Cancellation during file/socket I/O, sleep interruption, cancellation versus exit/detach, condition signal conservation under cancellation, and safe rejection of non-null invalid or reclaimed thread handles remain unverified. No console title or homebrew establishes the cleanup NIDs or buffer layout. Accepted asynchronous mode currently has no diagnostic for its deferred behavior.
- `--to-intel` guest module trampolines are covered only by a synthetic relinker test; no game title has been verified with them on Linux.
- [Quick syntax checks](../../tools/check_compile.py): GNU response files reject empty options, byte order marks, quoted CRLF, Windows text-mode EOF markers and escapes whose meanings differ between GCC and Clang, including backslashes in single quotes, most backslashes in double quotes and escaped line endings. Supply expanded compile arguments for those forms; the Ninja fallback uses `ninja -t compdb -x`.
- [Quick syntax checks](../../tools/check_compile.py) do not model every compiler option's operand count. A preprocessing mode following an unrecognized option without a joined value is rejected rather than risk removing that option's operand. Compiler wrappers with their own option grammar are not covered, except a leading `cmake -E env`, whose options other than `NAME=VALUE`, `--unset=`, `--modify` and `--` are rejected. Forwarded frontend actions (`-Xclang`, `-Xpreprocessor` and their joined forms) are rejected. Comma-forwarded options (`-Wp,`) allow only recognized macro/include operands; response-file tokens are rejected even as operands, and other options are rejected because unmodeled actions or output operands could bypass syntax analysis or write outputs. See the [Clang option grammar](https://clang.llvm.org/docs/ClangCommandLineReference.html).
- [Quick syntax checks](../../tools/check_compile.py) reject `-save-temps=` and `--save-temps=` values other than `cwd` and `obj` instead of passing them to the compiler: an unknown value fails on GCC, while newer Clang builds take any value as an output prefix and write preprocessed files even under `-fsyntax-only` (measured on Apple clang 21), so a passed-through mode either fails the check on one compiler or silently writes outputs on the other.

- Focus pause for rumble, not verified on hardware: real controllers (DualSense, Xbox, generic) and real focus changes on macOS and Linux have not been tested. The console-side behaviour is not measured; the pause is a host-side comfort setting and is not a console behaviour.

### Translator: FEX instruction tests that fail

[run_fex_asm.py](../../tools/translator/tests/run_fex_asm.py) runs the integer, flags, SSE and X87_F64 folders of FEX's instruction tests (1390 tests). The ones below fail; the runner reads this list with the pending fragments applied, and stops with an error when a test outside it fails or a test in it passes.

- 38 of the 107 not translated, MMX registers (`movq`, `movd`, `pabsb`, `pabsw`, `pabsd` on `mm` registers, `emms`): `H0F38/XX_00.asm`, `H0F38/XX_00_2.asm`, `H0F38/XX_01.asm`, `H0F38/XX_02.asm`, `H0F38/XX_03.asm`, `H0F38/XX_04.asm`, `H0F38/XX_05.asm`, `H0F38/XX_06.asm`, `H0F38/XX_07.asm`, `H0F38/XX_08.asm`, `H0F38/XX_09.asm`, `H0F38/XX_0A.asm`, `H0F38/XX_0B.asm`, `H0F38/XX_1C.asm`, `H0F38/XX_1D.asm`, `H0F38/XX_1E.asm`, `H0F3A/0_XX_0F.asm`, `OpSize/66_2A.asm`, `OpSize/66_2C.asm`, `OpSize/66_2D.asm`, `REP/F3_D6.asm`, `REPNE/F2_D6.asm`, `SSELanePreservation/cvtpi2pd.asm`, `SSELanePreservation/cvtpi2ps.asm`, `SSELanePreservation/movq2dq.asm`, `Secondary/14_XX_02.asm`, `Secondary/15_XX_0.asm`, `Secondary/xsave/xsave.asm`, `Secondary/xsave/xsave_avx.asm`, `Secondary/xsave/xsave_avx_x87.asm`, `Secondary/xsave/xsave_sse.asm`, `Secondary/xsave/xsave_x87.asm`, `TwoByte/0F_2A.asm`, `TwoByte/0F_2C.asm`, `TwoByte/0F_2D.asm`, `TwoByte/0F_60.asm`, `TwoByte/0F_61.asm`, `TwoByte/0F_62.asm`
- 41 of the 107 not translated, MMX registers (`movq`, `movd`, `pabsb`, `pabsw`, `pabsd` on `mm` registers, `emms`): `TwoByte/0F_63.asm`, `TwoByte/0F_64.asm`, `TwoByte/0F_65.asm`, `TwoByte/0F_66.asm`, `TwoByte/0F_67.asm`, `TwoByte/0F_68.asm`, `TwoByte/0F_69.asm`, `TwoByte/0F_6A.asm`, `TwoByte/0F_6B.asm`, `TwoByte/0F_6E.asm`, `TwoByte/0F_6E_2.asm`, `TwoByte/0F_6F.asm`, `TwoByte/0F_70.asm`, `TwoByte/0F_74.asm`, `TwoByte/0F_75.asm`, `TwoByte/0F_76.asm`, `TwoByte/0F_77.asm`, `TwoByte/0F_7E.asm`, `TwoByte/0F_7F.asm`, `TwoByte/0F_C4.asm`, `TwoByte/0F_C4_2.asm`, `TwoByte/0F_C5.asm`, `TwoByte/0F_C5_2.asm`, `TwoByte/0F_D1.asm`, `TwoByte/0F_D2.asm`, `TwoByte/0F_D3.asm`, `TwoByte/0F_D4.asm`, `TwoByte/0F_D5.asm`, `TwoByte/0F_D7.asm`, `TwoByte/0F_D8.asm`, `TwoByte/0F_D9.asm`, `TwoByte/0F_DA.asm`, `TwoByte/0F_DB.asm`, `TwoByte/0F_DC.asm`, `TwoByte/0F_DD.asm`, `TwoByte/0F_DE.asm`, `TwoByte/0F_DF.asm`, `TwoByte/0F_E0.asm`, `TwoByte/0F_E1.asm`, `TwoByte/0F_E2.asm`, `TwoByte/0F_E3.asm`
- 28 of the 107 not translated, MMX registers (`movq`, `movd`, `pabsb`, `pabsw`, `pabsd` on `mm` registers, `emms`): `TwoByte/0F_E4.asm`, `TwoByte/0F_E5.asm`, `TwoByte/0F_E7.asm`, `TwoByte/0F_E8.asm`, `TwoByte/0F_E9.asm`, `TwoByte/0F_EA.asm`, `TwoByte/0F_EB.asm`, `TwoByte/0F_EC.asm`, `TwoByte/0F_ED.asm`, `TwoByte/0F_EE.asm`, `TwoByte/0F_EF.asm`, `TwoByte/0F_F1.asm`, `TwoByte/0F_F2.asm`, `TwoByte/0F_F3.asm`, `TwoByte/0F_F4.asm`, `TwoByte/0F_F5.asm`, `TwoByte/0F_F6.asm`, `TwoByte/0F_F6_2.asm`, `TwoByte/0F_F7.asm`, `TwoByte/0F_F8.asm`, `TwoByte/0F_F9.asm`, `TwoByte/0F_FA.asm`, `TwoByte/0F_FB.asm`, `TwoByte/0F_FC.asm`, `TwoByte/0F_FD.asm`, `TwoByte/0F_FE.asm`, `X87_F64/D9_F6_F64.asm`, `X87_F64/D9_F7_F64.asm`
- 7 not translated, `mov` to or from a segment register: `Primary/Primary_8C.asm`, `Primary/Primary_8C_2.asm`, `PrimaryGroup/5_FF_05.asm`, `PrimaryGroup/5_FF_05_03_o32.asm`, `PrimaryGroup/5_FF_05_03_o32_imm.asm`, `PrimaryGroup/5_FF_05_03_o64.asm`, `PrimaryGroup/5_FF_05_03_o64_imm.asm`
- 7 not translated, 16-bit `push`, `pushf` and `enter`: `Primary/Primary_50_2.asm`, `Primary/Primary_68.asm`, `Primary/Primary_6A_2.asm`, `Primary/Primary_9C.asm`, `Primary/Primary_9D.asm`, `Primary/Primary_C8_o16.asm`, `PrimaryGroup/5_FF_06.asm`
- 3 not translated, `fnsave` and `fbld`: `X87_F64/DD_04_2_F64.asm`, `X87_F64/DD_04_F64.asm`, `X87_F64/DF_04_F64.asm`
- 6 not translated, `iretq`, `rdpid`, `sgdt`, `sldt`, `smsw`, `syscall`: `Primary/Primary_CF.asm`, `Secondary/06_XX_00.asm`, `Secondary/07_XX_00.asm`, `Secondary/07_XX_04.asm`, `Secondary/09_F3_07.asm`, `TwoByte/0F_02.asm`
- 1 not translated, an instruction `llvm-mc` does not disassemble: `Secondary/Prefetch.asm`
- 11 the translated test ends with signal 11, cause not diagnosed: `Displacement_Encoding.asm`, `MemoryData.asm`, `Primary/Primary_A0.asm`, `Primary/Primary_A2.asm`, `Primary/Primary_A6_REP_addrmod.asm`, `Primary/Primary_A6_addrmod.asm`, `Primary/Primary_AE_addrmod.asm`, `Primary/Primary_E8.asm`, `Primary/Primary_E9.asm`, `X87_F64/FXAM_Push_2_F64.asm`, `X87_F64/FXAM_Push_F64.asm`
- 5 wrong register values, cause not diagnosed: `Flags/Shift.asm`, `Primary/Primary_C9_o16.asm`, `TwoByte/0F_8B_16.asm`, `X87_F64/D9_F0_02_F64.asm`, `fld.asm`
