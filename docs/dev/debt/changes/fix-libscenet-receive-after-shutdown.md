# libSceNet

## add Functional

- [sceNetRecv, sceNetRecvfrom and sceNetRecvmsg](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) after a `sceNetShutdown` of the receive side - unmeasured on a console; Linux returns data that arrived before the shutdown first, where FreeBSD 11.4's `sorflush` discards it. Otherwise they return 0 with no sender address, as libkernel's `recv` does and as FreeBSD 11.4's [`soreceive_generic`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/uipc_socket.c#L1556-L1562) and [`soreceive_dgram`](https://github.com/freebsd/freebsd-src/blob/release/11.4.0/sys/kern/uipc_socket.c#L2199-L2203) do once the socket can receive no more.
