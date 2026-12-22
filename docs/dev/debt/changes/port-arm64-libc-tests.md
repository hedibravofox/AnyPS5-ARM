# libc

## add Functional

- On arm64 the [libc tests](../../../core/libs/prx/libc/CMakeLists.txt) that the arm64 job's `ARM64_LIBRARY_EXCLUDED` names do not run (60 of 477). `guest_update_env`, `guest_set_env`, `guest_math`, `guest_dinkumware_internals`, `guest_dinkumware_float_bits` and `guest_lgamma_large` and their cases use x87 or MMX instructions, or check the x87 flags that PS5 libc's math leaves set. Ten others call `long double` exports, which throw on arm64. Twenty catch in host code an exception libc throws, or walk host frames with libc's unwinder, which on arm64 walks only translated guest frames: the `unwind_` tests, `exception_compact_unwind` and the exception, `future`, `system_error`, `sto` and locale tests. Closes when: libc's `long double` exports work on arm64, the x87 flags are the translator's, and these tests run through the translator.
