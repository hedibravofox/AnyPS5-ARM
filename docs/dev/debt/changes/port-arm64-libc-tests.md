# libc

## add Functional

- On arm64 eleven [libc tests](../../../core/libs/prx/libc/CMakeLists.txt) (libc) fail natively. The eight `unwind_` tests (`unwind_cursor`, its four register forms, `unwind_callback_abi_backtrace`, `unwind_callback_abi_forced_unwind` and `unwind_enclosing_function`) drive libc's unwinder over host frames, and on arm64 it steps only translated guest frames. `guest_math_tgammal_precision` wants `tgammal(0.5)` to within 1e-17, but on arm64 `tgammal` goes through the host's double `tgamma` (53 bits), as FreeBSD 11's own does; the console's result is unmeasured. `guest_exception_pointer` and `guest_libcxx_exception_pointer` ask libc's runtime for an exception that host code caught through libc++abi's `__cxa_begin_catch`, which libc does not see, as on macOS x86-64. Closes when: `tgammal` is compared with the console and the others run as translated guest code in CI.
