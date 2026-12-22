# libpng16

## add Functional

- On arm64 the [libpng16 test](../../../core/libs/prx/libpng16/CMakeLists.txt) `guest_libpng16` (libpng16) fails natively: it stands in for a guest that saves its context with libc's `setjmp` before libpng reports an error through the registered `longjmp`, and on arm64 libc's `setjmp` and `longjmp` work only for a translated guest caller. `guest_libpng16_integers` runs. Closes when: the test runs as translated guest code in CI.
