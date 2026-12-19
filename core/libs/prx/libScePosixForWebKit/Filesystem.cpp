#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libScePosixForWebKit/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"
#include "prx/libkernel/Socket/include/SocketRuntime.hpp"
#include <array>
#include <cerrno>
#include <cstring>
#include <unistd.h>

namespace {

int Failure(int error) {
    *__error_nid_postfix() = error;
    return -1;
}

}

extern "C" int APS5_VABI isatty_nid_postfix(int descriptor) {
    if (GuestSocketIsOpen_nid_no_patch(descriptor)) {
        Failure(25);
        return 0;
    }
    if (::isatty(descriptor)) return 1;
    Failure(errno == EBADF ? 9 : 25);
    return 0;
}

extern "C" int APS5_VABI ttyname_r_nid_postfix(int descriptor, char* buffer, std::size_t length) {
    if (length == 0) return 34;
    if (buffer == nullptr) return 22;
    if (::isatty(descriptor) == 0) return errno == EBADF ? 9 : 25;
    std::array<char, 1024> name{};
    if (::ttyname_r(descriptor, name.data(), name.size()) != 0) return 25;
    const std::size_t size = std::strlen(name.data()) + 1;
    if (size > length) return 34;
    if (!GuestCopyOut_nid_no_patch(buffer, name.data(), size)) return 14;
    return 0;
}

extern "C" char* APS5_VABI ttyname_nid_postfix(int descriptor) {
    thread_local std::array<char, 1024> name{};
    const int error = ttyname_r_nid_postfix(descriptor, name.data(), name.size());
    if (error != 0) {
        *__error_nid_postfix() = error;
        return nullptr;
    }
    return name.data();
}
