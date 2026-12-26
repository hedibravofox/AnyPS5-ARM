# Native arm64 (no Rosetta): design

The translator is in `tools/translator` on `main`. How to build and use it: [native mode](../user/NATIVE.md). The goal is to run converted titles as arm64 processes, with no Rosetta; the engine builds for arm64 only.

## Where Rosetta sits in the x86-64 build this fork dropped

- **Guest code:** the relinked guest x86-64 code calls host prx functions directly. dyld writes host addresses into the guest's own GOT slots, and both sides use the SysV calling convention (`APS5_VABI` is empty off Windows).
- **Host code:** host code calls guest code through plain function pointers:
  - the process entry (`Aps5StartGuest`)
  - module init/fini
  - threads (`scePthreadCreate`), Ult, Fiber
  - `atexit`, `__cxa_atexit`, thread destructors, TSD destructors, once
  - signals, C++ exception callbacks and the DWARF unwinder
  - qsort/bsearch, locale facets, guest malloc replacement
  - AvPlayer, Ngs2, Font, Agc command buffer callbacks
- **Rosetta's role:** it runs all of it, guest code and prx libraries alike, because a process has one architecture.

## Approach: translate guest code ahead of time

When an app is made, the translator turns every guest function it finds into arm64 code. The relinker takes no part in this. The prx libraries build natively for arm64.

### Guest state

- **Registers:** translated code keeps the x86-64 architectural state in a per-thread `GuestState`: 16 GPRs, rip, flags, the 16 ymm registers, mxcsr, and the fs base.
- **Memory is shared:** guest memory is the host address space, so guest loads and stores are plain host loads and stores at the same addresses. No MMU is emulated, and guest pointers and host pointers are the same values.
- **Stack:** the guest stack is real memory. Guest `rsp` lives in `GuestState`, and translated functions use the native stack only for their own temporaries.

### Translation

- **Pipeline:** x86-64 is decoded with Capstone and lifted to LLVM IR, one LLVM function per guest function, operating on `GuestState`. LLVM optimizes it and emits arm64.
- **Flags:** flags are computed into `GuestState` fields; LLVM drops the dead ones.
- **SIMD:** SSE and AVX map to LLVM vector types, and 256-bit operations are lowered to two 128-bit NEON operations by LLVM.
- **Function discovery:**
  - the ELF entry, `DT_INIT`/`INIT_ARRAY`
  - exported and local symbols
  - direct call targets
  - code addresses in relocations (`R_X86_64_RELATIVE` into executable segments)
  - recursive descent over basic blocks
- **Indirect jumps:** an indirect jump inside a function dispatches over that function's known block addresses.
- **Indirect calls:** they go through a runtime lookup of guest address to native function. An unknown target stops the process with its guest address.

### Calling across the boundary

- **Guest to host:** a call whose target is outside the guest code ranges is a host function. The bridge passes rdi, rsi, rdx, rcx, r8, r9 as x0–x5, guest stack arguments 7 and 8 as x6 and x7, and xmm0–7 as v0–v7. It returns x0/x1 into rax/rdx and v0/v1 into xmm0/xmm1. Both ABIs split integer and vector arguments into separate register files, so this covers every export with up to 8 integer and 8 vector arguments passed in registers. Variadic exports differ (Apple arm64 passes variadic arguments on the stack), and so do `va_list` and `long double`; those exports need per-signature bridges, and there are 26 variadic `APS5_VABI` exports. An export that returns through a hidden result pointer takes it in rdi on the console and in x8 on arm64. `tools/translator/host_abi.py` reads every export's lowering in the engine build's IR for both architectures, pairs the arguments and lays each side out in registers and stack slots. Packaging links its output into the title. Exports that only add the hidden result pointer are listed in `aps5_hidden_result_exports`, and the runtime calls them through `aps5_host_bridge_result`, which passes rdi as x8, the following arguments from x0, and returns rdi in rax. Any other difference gets a generated plan in `aps5_abi_exports`: structures split into eightbytes or passed in x86-64 stack memory, arm64 homogeneous floating-point aggregates in v registers, structures that arm64 passes as a pointer to a copy, `__int128` register pairs, and results packed differently (a `float _Complex` in xmm0 against s0 and s1, a structure returned through a hidden pointer on x86-64 only). The plan's marshal function fills an `Aps5HostFrame` (x0–x8, q0–q7 and the stack bytes) from the guest state, `aps5_host_call_frame` makes the call, and its result function writes the result where the guest expects it. A `long double` is 80-bit on the console, passed in stack memory and returned in st0 and st1. On arm64 it is either a double or, in libc, `X87LongDouble`: a 16-byte structure holding the same 80 bits, passed as an `i128` register pair, with its complex form passed through a pointer to a copy and returned through x8. The plan converts each double one in an argument, alone or inside a structure. It copies the 80 bits of an `X87LongDouble`, or of a structure made only of long doubles, unchanged. A returned one is read in either form and pushed onto the guest's x87 stack, which holds doubles (see the translator's x87 entry in [TechnicalDebt.md](TechnicalDebt.md)). On the engine build of 2026-12-21 that is 929 hidden-result exports and 647 plans, and the report lists no export it cannot translate.
- **Host to guest:** the guest image lives in a data segment, so a host function pointer to guest code faults when it is called. The runtime's SIGBUS/SIGSEGV handler looks the address up in the function table and resumes at `aps5_enter` with the translated function in x16, so the many callback sites (the process entry through `Aps5StartGuest`, thread entries, atexit, library callbacks) need no change. `aps5_enter` builds or reuses the thread's `GuestState` and TLS block, copies the AAPCS arguments into the SysV registers and the guest stack, pushes a return address, runs the translated function, and returns rax/rdx and xmm0/xmm1 as x0/x1 and q0/q1. Faults the redirect does not own go to the previous handler (the write watch chains the same way).
- **Variadic exports:** Apple arm64 passes variadic arguments on the stack, one 8-byte slot each in call order, while the guest passes them in its remaining integer and vector registers, so the two lists cannot be converted without the types. `host_abi.py` lists every variadic export in `aps5_variadic_exports` with the integer and vector registers its named arguments take. The bridge calls it with two marked slots on the stack that name the running guest call. The export's `va_start` gives a list starting at those slots, and libc's argument lists hand them to `aps5_guest_va_list`, which returns a System V va_list over the guest's registers and stack. A host caller's own arguments never carry the mark, so the same export still reads them the arm64 way. `GuestVarargs.hpp` still uses the older `aps5_guest_va_start`, which takes the register counts from its caller.
- **Exceptions from host code:** an exception libc throws is caught by host code when a host frame between the throw and the innermost guest call handles it. `aps5_host_call_boundary` gives the native frame of that guest call, so libc's search of host frames stops there and continues over the guest frames when no host frame handles it.
- **Linked guest modules:** the translator writes each module's load bias, name and program headers to `__APS5DATA,__modules`. libc's `dl_iterate_phdr` lists them after the program, so the unwinder and `sceKernelGetModuleInfoForUnwind` find a module's exception tables.
- **A title's own libc:** its `longjmp` and unwinder load rsp from a saved context and end in `ret`. A function that replaces rsp compares rsp and the return address with those at its entry (`EmitReturn`). When they differ, `aps5_guest_return` unwinds the native frames to the guest frame that owns the new rsp, like the engine's `longjmp`. An indirect jump into another function's body does the same through `aps5_guest_jump`. The target must be a landing pad of the call in progress or the return of a `setjmp`.
- **Routine tables:** V8 stores its built-in routines as one block of code and a read-only table of {code offset, code size, metadata offset, metadata size}, and computes their addresses at run time. `RoutineTables.cpp` finds such a table by its own consistency, and the code by the `int3` padding between routines; the table does not hold the code's address. Every routine becomes a function. Code in a routine that no branch reaches is an exception handler. A jump out of a routine compares the guest return address with the one at entry: a routine that pushed another address calls the target and then returns there, and one that moved rsp up unwinds to the frame that owns it (`LeaveTo`).
- **`setjmp` and `longjmp`:** a call to an import named `setjmp`, `_setjmp`, `sigsetjmp`, `getcontext` or `swapcontext` makes its return address a place the function can resume. Such a function catches guest unwinds at every call, as functions with C++ landing pads do. `aps5_guest_unwind_catch` takes the frame's range: from rsp after the active call up to, but not including, rsp before the function's return address. So a jump lands in the frame that owns the saved rsp, even when stack arguments moved rsp between the two calls. The libc exports read the caller's registers with `aps5_guest_unwind_capture` and `aps5_guest_fp_control`. `longjmp` writes them back with `aps5_guest_set_fp_control` and resumes with `aps5_guest_unwind_resume`, which unwinds the native frames in between. Once a program has started a context, libkernel registers `aps5_guest_context_jump_handler`: a jump to a stack that another context owns switches to that context instead of unwinding.
- **Fibers:** libSceFiber switches native stacks itself and gives each guest fiber a `GuestState` of its own (`aps5_guest_fiber_start`, `aps5_guest_fiber_resume`, `aps5_guest_fiber_destroy`). A fiber's translated frames hold its state, so they stay right when the fiber resumes on another host thread; resuming copies the thread's `fsBase` and `gsBase` into it. A fiber's guest stack is its context. A contextless fiber's guest stack is the thread's, below the call that ran it.
- **User contexts:** `aps5_guest_context_capture` gives libkernel's `getcontext` and `swapcontext` every guest register, the flags and an `fxsave` image laid out as the lifter's `fxsave` writes it. `aps5_guest_context_resume` loads a context into the running guest call's state and unwinds to its rip and rsp, like `longjmp`. A context whose rip is a translated function entry or host code, such as the one `makecontext` builds, starts on a new host stack with a `GuestState` of its own through `aps5_guest_context_start`. libkernel keeps one such stack for each guest stack and switches to it when a context on that guest stack is resumed. `aps5_guest_code_kind` tells the three kinds of address apart.
- **Raised exceptions:** libkernel's signal handler calls `aps5_guest_interrupt`. A thread inside a host call has all its guest registers in its `GuestState`, so the guest handler runs at once. A thread in translated code holds them in host registers, so the request is noted in the `GuestState`, and the handler runs at the next loop head or host call. Loop heads, indirect jumps and backward tail calls read the request (`EmitPoll`). An innermost loop whose counter moves by a constant every iteration has no check, because it would stop LLVM from vectorizing it. `aps5_guest_claim_fault` takes the runtime's own faults before libkernel gives a fault to a guest handler.
- **TLS:** `fs:` accesses read `GuestState.fsBase`, which is set per thread from the guest TLS allocator. The `gs:`/pthread-key stubs of the Rosetta mode are not used.

### Hard parts, in order of risk

1. **Non-local control flow:** guest `setjmp`/`longjmp` and C++ landing pads resume an older translated frame by unwinding the native frames in between. Fibers and user contexts switch native stacks and guest states together. Ult needs no switch, because it runs each ulthread on a thread of its own.
2. **Memory ordering:** x86 is TSO and arm64 is weakly ordered. The hardware TSO mode of Apple silicon has no public interface. Guest loads and stores can be emitted as acquire and release (`LDAPR`/`STLR`); that costs throughput, so it is a translation option.
3. **Coverage:** every instruction the titles use must be lifted exactly. [Tests](../user/NATIVE.md#tests) translate small programs and compare what they print, some with the same C file built for x86-64 and run under Rosetta, and run FEX's x86 instruction tests through the translator.
4. **Tooling at conversion time:** making an app needs LLVM and a linker on the Mac. A direct arm64 emitter is the alternative if that is a problem.

## Building and running the translator

The translator builds on its own because it needs LLVM (Homebrew `llvm`). Capstone 5.0.9 is the `3rdparty/capstone` submodule, built from source with only its x86 architecture:

```sh
cmake -S tools/translator -B build-translator -G Ninja -DLLVM_DIR=$(brew --prefix llvm)/lib/cmake/llvm
ninja -C build-translator
python3 tools/translator/tests/run_native_fixtures.py build-translator build-arm64/core/libs/libs
```

`aps5-translator <eboot.elf> <guest.o>` writes one arm64 object with the lifted functions, the guest image and the function table. The image's relocated slots are symbolic, so the host linker binds the guest's imports to the NID exports of the arm64 prx libraries. Linking it with `libaps5-translator-runtime.a` and the needed `.prx` files gives a native executable.

### Output version

An installed game keeps its finished translation while the translator's output stays the same. `tools/translator/output_version.json` holds a version of that output and a checksum of everything that decides it. After each change to the translator, build it and run `tools/translator/output_version.py record --build <build>`:

- with `--raise` when the objects change, or may change. That includes every fix of the generated code, a new Capstone, and a change of the runtime that needs new objects
- without it only when they stay the same. CI then compares the test programs with the base commit's translator, and the pull request lists parts of at least two real games compared with `compare-title`

LLVM, the compiler and the macOS SDK count too, so an update of Homebrew's LLVM or of Xcode needs the same decision. CI cannot show that the objects stay the same then, because it builds both translators with the new tools: raise, or compare with the translator of a toolkit made before the update. CI makes the check only on the fork's own Mac; other runners have other tools.

The launcher reads the toolkit's `translator/output.txt`. The same `output` line keeps the translated parts, and so does a translator listed as `formerly`; the game is then only linked again. `formerly` takes the SHA-256 that the launcher makes of a released toolkit's signed `aps5-translator` and the files in `translator/lib`. Without a readable `output.txt`, every other translator program translates the game again. Parts of an earlier translator are kept only when the set is complete: each part has the checksum listed in the game's `parts.txt`, or, for games installed before that list existed, is a whole Mach-O object. Anything else is translated in full, and so is a stopped translation of another translator. The launcher shows which of the two it does.

A wrong "same" keeps faulty code in installed games; a needless raise costs one new translation. When in doubt, raise.

## State

The homebrew DOOM and the games in the [compatibility list](../user/COMPATIBILITY.md) reach gameplay as arm64 processes, with no Rosetta in the process. Open points are in [TechnicalDebt.md](TechnicalDebt.md).
