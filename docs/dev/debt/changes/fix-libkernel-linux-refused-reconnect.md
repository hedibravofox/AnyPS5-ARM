# libkernel

## change [Socket error numbers]

- [Socket error numbers](../../../core/libs/prx/libkernel/Socket/include/SocketError.hpp) (libkernel) - a host socket error becomes the FreeBSD 11 `errno.h` number of the same name; the numbers are not checked on the console. A host error with no FreeBSD socket counterpart becomes `EIO`. Once a stream `connect` has failed, every later `connect` on that socket returns `ECONNREFUSED` instead of letting the host start another attempt, as FreeBSD 11.4's `tcp_usr_connect` answers any dropped connection, a timed-out one included. Linux remembers any refusal, abort, reset or timeout a `connect` reports, the first one included. Not measured on a console.
