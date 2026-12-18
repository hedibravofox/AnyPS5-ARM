# Coding Conventions

### C++ Naming Conventions

- Interface names (classes containing only pure virtual methods with no implementation) start with `I`, as in C#.
- Class names and public method names use PascalCase.
- Private method and field names use camelCase.
- Function argument names use camelCase.
- Template parameter names follow the C# style: `TKey`, `TValue`, `TIterator`.

---

Comments in code can only be added to indicate areas of [technical debt](TechnicalDebt.md) (only by a human), the end of `#endif`, the end of namespace, and the licence and copyright notice of code adapted from an upstream source, as described in [AGENTS.md](../../AGENTS.md).

[Conventional Commits](https://www.conventionalcommits.org/en/v1.0.0/)

There's no need to add image files to the repository. You can add images to the [gist](https://gist.github.com/boykopovar/0e53f2e1426f29ecd41e3b51540b8a90) comments and paste a link into the md file.

### Host writes into guest memory

Host code that writes into guest memory through the kernel or a native library must hold a `GuestArena::HostWrite` ([GuestArena.hpp](../../core/libs/prx/libc/include/GuestArena.hpp)) over the destination range for the whole write. This covers file reads (`read`, `pread`), socket receives and other calls that fill a caller's buffer.

On macOS the write watch leaves every watched guest page read-only between collections (see the write-watch entry in [debt/libc.md](debt/libc.md)). A kernel-mode write into such a page doesn't fault into the watch. It fails instead, with `EFAULT` on macOS. `HostWrite` opens the pages and makes sure the write is recorded.

- A write that completes later on another thread (asynchronous reads) is bracketed where the bytes land, not where the request was issued.
- Ordinary CPU stores from host C++ code need no bracket: the write watch records them (through a fault where the page is protected).
- A GPU import of guest memory uses `HostImportAccess`, not `HostWrite`.
- Third-party code that writes guest memory on its own (driver threads, library worker threads) can't be bracketed. List it in that library's debt file.

`python3 tools/guest_pointer_audit.py [library ...]` lists exported functions that read or write a guest pointer parameter directly (`->`, `[]`, `*`, or a raw `mem*`, `str*` or `std::copy` call) instead of through `GuestCopyIn_nid_no_patch`, `GuestCopyOut_nid_no_patch` or the `CopyGuest*` helpers in [General.hpp](../../core/libs/prx/libc/include/General.hpp), which report unmapped or unwritable memory instead of faulting. The error such an export returns is decided per function; `--json` prints the findings for scripts. It is a report by default; `--require-zero` exits 1 when the named libraries report any finding, and one CTest uses it for `libSceVideoOut` only. It sees only accesses in the export's own body, so a pointer passed to a helper or copied to a local is not followed and an empty report does not prove a library safe.

A JSON finding gives the library, repository-relative source file, function, and parameter name. Its `line` points to
the first access found for that parameter in the definition. `kinds` lists the distinct access forms found there, so
several uses of one parameter can share a finding.

The checked copies cost more than a plain store. On Linux x86_64, `GuestCopyIn_nid_no_patch` and `GuestCopyOut_nid_no_patch` use a copy guarded by a fault handler (`GuestFaultCopy`) once its handlers are installed. With `APS5_GUEST_COPY_SYSCALL` set, when the handlers fail to install, and on other Linux hosts, they fall back to a `process_vm_readv` or `process_vm_writev` system call. On that system call path a write measured about 330 ns per output in [#20589](https://github.com/boykopovar/AnyPS5/pull/20589) (`modf` and `modff` on an i7-13700K, against 1.3-1.4 ns for a plain store); reads and the fault-guarded copy are not measured. Build an output in a host buffer and write it with one copy rather than one per element or per character. A frequently called export can still receive an invalid pointer, so keep a direct guest access only where its cost is measured and the library's debt file records the pointer assumption.
