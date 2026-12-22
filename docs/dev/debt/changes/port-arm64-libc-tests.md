# libc

## add Functional

- On arm64 eleven [libc tests](../../../core/libs/prx/libc/CMakeLists.txt) (libc) fail natively. The eight `unwind_` tests (`unwind_cursor`, its four register forms, `unwind_callback_abi_backtrace`, `unwind_callback_abi_forced_unwind` and `unwind_enclosing_function`) drive libc's unwinder over host frames, and on arm64 it steps only translated guest frames. `guest_math` stops at `lgammaf_r(-0x1p-149f)` with denormals-are-zero set, which gives infinity and the divide-by-zero flag where x86-64 gives 105.36 and the inexact flag; on macOS x86-64 it fails too, at the rounding of `_FSinh`. `guest_exception_pointer` and `guest_libcxx_exception_pointer` ask libc's runtime for an exception that host code caught through libc++abi's `__cxa_begin_catch`, which libc does not see, as on macOS x86-64. Closes when: `guest_math` passes and the others run as translated guest code in CI.
