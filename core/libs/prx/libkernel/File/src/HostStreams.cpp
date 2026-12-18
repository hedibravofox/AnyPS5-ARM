#include "prx/libkernel/File/include/HostStreams.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>

namespace {


bool OpenAtStart(int fd) {
    const int savedErrno = errno;
    const bool open = ::fcntl(fd, F_GETFD) != -1;
    errno = savedErrno;
    return open;
}

const std::array<bool, 3> g_hostStreams = {OpenAtStart(0), OpenAtStart(1), OpenAtStart(2)};

}

namespace File {

bool IsHostStream(int fd) {
    return fd >= 0 && fd < static_cast<int>(g_hostStreams.size()) && g_hostStreams[static_cast<std::size_t>(fd)];
}

}
