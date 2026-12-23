# libc

## add Functional

- On arm64 `guest_math_tgammal_precision`, a [libc test](../../../core/libs/prx/libc/CMakeLists.txt) (libc), fails natively: it wants `tgammal(0.5)` to within 1e-17, but there `tgammal` goes through the host's double `tgamma` (53 bits), as FreeBSD 11's own does; the console's result is unmeasured. Closes when: `tgammal` is compared with the console.
- On arm64 the tests of [libc's unwinder](../../../core/libs/prx/libc/src/exception/Unwind.cpp) and of guest exceptions run as translated guest code in the [translator's CI job](../../../tools/translator/tests/run_native_fixtures.py) (libc): `unwind_smoke` stands in for `unwind_cursor`, `unwind_enclosing_function`, `unwind_callback_abi_backtrace` and `unwind_callback_abi_forced_unwind`, `exception_pointer_smoke` for the catching parts of `guest_exception_pointer` and `guest_libcxx_exception_pointer`, and `exception_virtuals_smoke` for those of `guest_libc_internal_exception_virtuals`. The unwind cursor's `getFunctionName` is not checked there: it asks the host's `dladdr`, which does not know the functions of a translated image. Closes when: the cursor names guest functions from the image's own symbols.
