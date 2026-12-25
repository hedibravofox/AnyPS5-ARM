# libkernel

## change [connect to the unspecified address]

- [connect to the unspecified address](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - `connect` on an `AF_INET6` socket replaces `::` with `::1`, as FreeBSD 11.4's `in6_pcbladdr` does. None of this was measured on a console. [sceNetConnect and sceNetSendto](../../../core/libs/prx/libSceNet/Export.cpp) do the same
