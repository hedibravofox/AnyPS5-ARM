# libcurl

## add Functional

- [Unix socket paths](../../../core/libs/prx/libcurl/src/CurlSockets.cpp) - a guest Unix domain socket is bound and reached through its resolved host path, and macOS holds that path in a 104-byte `sun_path`, so a socket whose guest path resolves under a deep host folder cannot be bound or connected (`guest_curl_sockets` fails when the build folder is long); a fix would bind through a short host alias of the guest folder
