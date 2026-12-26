# libkernel

## add Functional

- [Sockets passed in a message](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) - when a guest passes a Unix-domain socket with `sendmsg` and closes its own descriptor before the message is received, macOS sometimes shuts the socket's receiving side down on the way: its peer's send then fails with `EINVAL` (datagram) or it reads the end of the stream. A program with only macOS calls shows it on macOS 27.3 in about 6 of 100 messages with two datagram sockets and about 8 of 100 with two stream sockets, and never when another descriptor for the socket stays open until the message is received. FreeBSD keeps such a socket usable. `guest_socket_rights` can fail its first try for this reason
