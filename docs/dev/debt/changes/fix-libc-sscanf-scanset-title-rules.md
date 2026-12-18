# libc

## add Functional

- [Narrow stream scansets](../../../core/libs/prx/libc/src/Formatting.cpp) (libc): on Linux and macOS, `fscanf`, `vfscanf`, `scanf`, `vscanf` and their `_s` forms hand narrow scansets to the host scanner: its range rules apply, not the titles' (measured with `sscanf` and `sscanf_s` only), and a negated set reads a NUL byte. On Linux, `fscanf` formats without a narrow `%c` use glibc
