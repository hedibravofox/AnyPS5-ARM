# libSceNet

## add Functional

- [sceNetConnect](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) to a loopback port that a guest socket holds without listening returns `ECONNREFUSED` on macOS when the connecting socket is blocking, as FreeBSD's reset for the same SYN would. XNU drops that SYN instead, so the host connect only ever times out. The check covers a port that a guest socket in the same family binds to the loopback or wildcard address. It does not cover a non-blocking connect, which still waits for the host's TCP connect timeout, or a port held by a host socket outside the guest set. Closes when: compared with a console module, and the non-blocking and host-socket cases are handled.
- [sceNetRecv, sceNetRecvfrom and sceNetRecvmsg](../../../core/libs/prx/libSceNet/Export.cpp) (libSceNet) with no room for data return 0 at once on an empty datagram socket. On macOS they first wait up to 1 ms, because a loopback datagram can arrive after its `sendto` has returned: in 20,000 sends on macOS 27, about a third arrived late, 5 us in the median and 99 us at most. Closes when: the wait is replaced by a count of the guest's own datagrams in flight.
