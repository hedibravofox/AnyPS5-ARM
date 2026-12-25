# libkernel

## change [socketpair]

- [socketpair](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - the pair is the host's `AF_UNIX` pair; `SOCK_SEQPACKET` throws, as macOS has none. `AF_UNIX` paths are not resolved: `bind`, and a `connect` or addressed `sendto` that FreeBSD 11.4 passes to `unp_connect`, report `EAFNOSUPPORT`, and `connect` on a datagram end keeps it connected where FreeBSD disconnects it first
