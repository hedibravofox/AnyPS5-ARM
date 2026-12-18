# libkernel

## change [send and recv]

- [send, recv, sendto and recvfrom](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - Linux and macOS return the bytes copied before a fault on a stream, where FreeBSD returns `EFAULT`. On macOS a datagram whose copy into a `recv` buffer faults stays queued, where `recvfrom` drops it as FreeBSD does.
