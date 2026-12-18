# libc

## add Functional

- [setvbuf sizes](../../../core/libs/prx/libc/src/StandardStreams.cpp) (libc) - in the buffered modes a size whose `int` value is negative returns `EOF` without touching the stream, as FreeBSD 11.4's [`setvbuf`](https://github.com/freebsd/freebsd-src/blob/d106002967eff712894ab8b5337bbbff106ce5e0/lib/libc/stdio/setvbuf.c#L57-L64) does; not measured on a console. Closes when: `setvbuf` is measured on a console with these sizes.
