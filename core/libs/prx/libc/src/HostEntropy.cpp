#include "prx/libc/include/HostEntropy.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <system_error>
#ifdef __APPLE__
#include <sys/random.h>
#else
#include <unistd.h>
#endif

void HostEntropy_nid_no_patch(void* buffer, std::size_t size) {
    if (size == 0)
        return;
    if (buffer == nullptr)
        throw std::invalid_argument("HostEntropy: null buffer");
    auto* bytes = static_cast<unsigned char*>(buffer);
    std::size_t remaining = size;
    constexpr std::size_t MaxChunk = 256;
    while (remaining > 0) {
        const std::size_t chunk = std::min(MaxChunk, remaining);
        if (getentropy(bytes, chunk) != 0)
            throw std::system_error(errno, std::generic_category(), "HostEntropy: getentropy failed");
        bytes += chunk;
        remaining -= chunk;
    }
}
