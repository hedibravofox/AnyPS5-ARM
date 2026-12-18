#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/include/GuestArena.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <stdexcept>

#include <sys/mman.h>
#include <unistd.h>

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "libwebrtc CryptoOptions check failed at line %u\n", location.line());
    std::abort();
}

template<typename TAction> void RequireInvalidArgument(TAction action, std::source_location location = std::source_location::current()) {
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    Require(false, location);
}

bool Same(const WebRtcCryptoOptions& left, const WebRtcCryptoOptions& right) {
    return std::memcmp(&left, &right, sizeof(WebRtcCryptoOptions)) == 0;
}

class GuardedPage {
public:
    GuardedPage() {
        size_ = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
        void* mapped = mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(mapped != MAP_FAILED);
        address_ = mapped;
    }
    ~GuardedPage() {
        if (!address_)
            return;
        munmap(address_, size_);
    }
    template<typename T>
    T* As() const {
        return static_cast<T*>(address_);
    }
    void SetReadOnly() const {
        Require(mprotect(address_, size_, PROT_READ) == 0);
    }
    void SetInaccessible() const {
        Require(mprotect(address_, size_, PROT_NONE) == 0);
    }

private:
    void* address_ = nullptr;
    std::size_t size_ = 0;
};

void TestEveryCombination() {
    GuardedPage sourcePage;
    GuardedPage copyPage;
    auto* source = sourcePage.As<WebRtcCryptoOptions>();
    auto* copy = copyPage.As<WebRtcCryptoOptions>();
    for (unsigned bits = 0; bits < 32; ++bits) {
        *source = WebRtcCryptoOptions{{(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0}, {(bits & 16) != 0}};
        std::memset(copy, 0xA5, sizeof(*copy));
        _ZN6webrtc13CryptoOptionsC1ERKS0__nid_postfix(copy, source);
        Require(Same(*copy, *source));
    }
}

void TestSelfCopy() {
    GuardedPage page;
    auto* options = page.As<WebRtcCryptoOptions>();
    *options = WebRtcCryptoOptions{{false, true, false, true}, {true}};
    const WebRtcCryptoOptions expected = *options;
    _ZN6webrtc13CryptoOptionsC1ERKS0__nid_postfix(options, options);
    Require(Same(*options, expected));
}

void TestNullArgumentsThrow() {
    GuardedPage page;
    auto* options = page.As<WebRtcCryptoOptions>();
    *options = WebRtcCryptoOptions{{true, false, true, true}, {false}};
    const WebRtcCryptoOptions expected = *options;
    RequireInvalidArgument([&] { _ZN6webrtc13CryptoOptionsC1ERKS0__nid_postfix(nullptr, options); });
    RequireInvalidArgument([&] { _ZN6webrtc13CryptoOptionsC1ERKS0__nid_postfix(options, nullptr); });
    Require(Same(*options, expected));
}

std::uintptr_t g_expectedHostWriteAddress = 0;
std::size_t g_expectedHostWriteSize = 0;
std::size_t g_expectedHostWriteHits = 0;

void ClobberErrnoHostWriteHook(std::uintptr_t address, std::size_t bytes) {
    if (address == g_expectedHostWriteAddress && bytes == g_expectedHostWriteSize)
        ++g_expectedHostWriteHits;
    errno = EIO;
}

struct ScopedHostWriteHook {
    ScopedHostWriteHook() {
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(&ClobberErrnoHostWriteHook);
    }
    ~ScopedHostWriteHook() {
        GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    }
};

void TestGuardedArgumentsThrow() {
    GuardedPage guard;
    guard.SetInaccessible();
    GuardedPage optionsPage;
    auto* options = optionsPage.As<WebRtcCryptoOptions>();
    *options = WebRtcCryptoOptions{{true, false, true, true}, {false}};
    const WebRtcCryptoOptions expected = *options;
    RequireInvalidArgument([&] { _ZN6webrtc13CryptoOptionsC1ERKS0__nid_postfix(guard.As<WebRtcCryptoOptions>(), options); });
    RequireInvalidArgument([&] { _ZN6webrtc13CryptoOptionsC1ERKS0__nid_postfix(options, guard.As<const WebRtcCryptoOptions>()); });
    Require(Same(*options, expected));

    GuardedPage readOnly;
    readOnly.SetReadOnly();
    const ScopedHostWriteHook hook;
    g_expectedHostWriteAddress = reinterpret_cast<std::uintptr_t>(readOnly.As<WebRtcCryptoOptions>());
    g_expectedHostWriteSize = sizeof(WebRtcCryptoOptions);
    g_expectedHostWriteHits = 0;
    errno = 71;
    RequireInvalidArgument([&] { _ZN6webrtc13CryptoOptionsC1ERKS0__nid_postfix(readOnly.As<WebRtcCryptoOptions>(), options); });
    Require(g_expectedHostWriteHits == 1 && errno == 71);
}

}

int main() {
    TestEveryCombination();
    TestSelfCopy();
    TestNullArgumentsThrow();
    TestGuardedArgumentsThrow();
    return 0;
}
