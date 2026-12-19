# libkernel

## remove [Sleeps shorter than 50 us on Windows]

# libkernel_sys

## change [__sys_nanosleep]

- [__sys_nanosleep](../../../core/libs/prx/libkernel_sys/AdditionalExports.cpp) (libkernel_sys) follows FreeBSD 11.4 libc's [`nanosleep.c`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/lib/libc/sys/nanosleep.c) as the raw system call underneath `nanosleep`, executing without cancellation checks through `sceKernelNanosleep` and mapping errors to errno and -1. It inherits libkernel's sleep limits: `rmtp` is never written, `EINTR` is not produced, seconds are capped at `INT32_MAX / 2`, [short sleeps can wake early](libkernel.md#functional), and on a PS5 payload process (firmware 11.60) a 10 ms sleep took about 10.1 ms with `rmtp` untouched, `nsec` 1000000000 and -1 returned `EINVAL`, `sec` -1 returned 0 at once and a null `rqtp` returned `EFAULT`, as here for the return values and errors; `EINTR` and the upper limit were not measured.
