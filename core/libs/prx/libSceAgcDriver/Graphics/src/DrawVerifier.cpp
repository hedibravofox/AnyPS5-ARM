#include "prx/libSceAgcDriver/Graphics/include/DrawVerifier.hpp"
#include <atomic>

namespace AgcDriver::Graphics {

namespace {
std::atomic<const DrawVerifier*> installed{nullptr};
}

void InstallDrawVerifier(const DrawVerifier* verifier) noexcept {
    installed.store(verifier, std::memory_order_release);
}

const DrawVerifier* InstalledDrawVerifier() noexcept {
    return installed.load(std::memory_order_acquire);
}

bool DrawsCompareSpirv() noexcept {
    const auto* verifier = InstalledDrawVerifier();
    return verifier != nullptr && verifier->twin != nullptr;
}

}
