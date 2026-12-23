# libpng16

## add Functional

- On arm64 the [libpng16 test](../../../core/libs/prx/libpng16/CMakeLists.txt) `guest_libpng16` (libpng16) leaves out the errors that a guest leaves with its own `setjmp` and `longjmp`, which work only for a translated guest caller. The translator's fixture `libpng_smoke` runs them as translated guest code, but it cannot see the count of jump records, so a record that an error leaves behind goes unnoticed. Closes when: a translated fixture checks the jump record count.
