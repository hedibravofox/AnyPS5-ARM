# libpng16

## add Functional

- On arm64 the [libpng16 test](../../../core/libs/prx/libpng16/CMakeLists.txt) `guest_libpng16` does not run in the arm64 job: it stands in for a guest that saves its context with libc's `setjmp` before libpng reports an error through the registered `longjmp`, and libc's `setjmp` and `longjmp` throw on arm64 until the translator provides the guest's registers. `guest_libpng16_integers` runs. Closes when: libc's `setjmp` works on arm64 and the test runs through the translator.
