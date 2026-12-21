# libc

## add Functional

- On arm64 the [libc tests](../../../core/libs/prx/libc/CMakeLists.txt) that the arm64 job's `ARM64_LIBRARY_EXCLUDED` names do not run (50 of 477). `guest_update_env`, `guest_set_env`, `guest_math`, `guest_dinkumware_internals`, `guest_dinkumware_float_bits` and `guest_lgamma_large` and their cases use x87 or MMX instructions, or check the x87 flags that PS5 libc's math leaves set. Ten others call `long double` exports, which throw on arm64. The eight `unwind_` tests drive libc's unwinder API over host frames, which on arm64 steps only translated guest frames. `guest_exception_pointer` and `guest_libcxx_exception_pointer` ask libc's runtime for an exception that host code caught through libc++abi's `__cxa_begin_catch`, which libc does not see, as on macOS x86-64. Closes when: libc's `long double` exports work on arm64, the x87 flags are the translator's, and these tests run through the translator.
