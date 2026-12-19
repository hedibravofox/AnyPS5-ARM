# libkernel

## change [connect to the unspecified address]

- [connect to the unspecified address](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - `connect` on an `AF_INET6` socket replaces `::` with `::1`, as FreeBSD 11.4's `in6_pcbladdr` does, also on Linux, whose `tcp_v6_connect` and `ip6_datagram_connect` would use `::ffff:127.0.0.1` for a socket bound to a v4-mapped address. None of this was measured on a console. [sceNetConnect and sceNetSendto](../../../core/libs/prx/libSceNet/Export.cpp) do the same
