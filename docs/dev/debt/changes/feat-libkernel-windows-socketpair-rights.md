# libkernel

## change [sendmsg and recvmsg]

- [sendmsg and recvmsg](../../../core/libs/prx/libkernel/Socket/src/Udp.cpp) (libkernel) pass descriptors in `SCM_RIGHTS` messages on Unix sockets in FreeBSD's guest layout: a 12-byte `cmsghdr`, data at offset 16, `CMSG_SPACE` records. Linux uses the host's `SCM_RIGHTS`, which merges the messages of one `sendmsg` into one record (FreeBSD keeps one each) and gives a received socket default options. Passing a kqueue returns `EOPNOTSUPP`, as `unp_internalize` does; a random device, directory or JIT shared memory descriptor throws, as do zero-byte stream sends with descriptors, other control message types and control data on IP sockets. `MSG_PEEK` with a control buffer reads only the data and leaves the descriptors queued.
