#include "prx/libc/include/LegacySignals.hpp"
#include <array>
#include <cstring>
#include <stdexcept>

extern "C" bool SigvecMissingBackend_nid_no_patch(decltype(&sigvec_nid_postfix) first,
    decltype(&sigvec_nid_postfix) second, const void* core) {
    if (reinterpret_cast<const void*>(&LegacySigvec_nid_no_patch) != core) return false;
    for (const auto function : std::array{first, second}) {
        bool threw = false;
        try {
            function(30, nullptr, nullptr);
        } catch (const std::runtime_error& error) {
            threw = std::strcmp(error.what(), "sigvec: libkernel has not registered sigaction") == 0;
        }
        if (!threw) return false;
    }
    return true;
}
