#include "prx/libwebrtc/libwebrtc.hpp"
#include "prx/libc/include/GuestCpu.hpp"

#include <cstdio>
#include <cstdlib>
#include <source_location>

namespace {

void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (condition) return;
    std::fprintf(stderr, "libwebrtc GetAvailableCpuFeatures check failed at line %u\n", location.line());
    std::abort();
}

}

int main() {
    WebRtcAvailableCpuFeatures features = _ZN6webrtc23GetAvailableCpuFeaturesEv_nid_postfix();
    Require(features.sse2);
#if defined(__x86_64__)
    __builtin_cpu_init();
    Require(features.sse2 == (__builtin_cpu_supports("sse2") != 0));
    Require(features.avx2 == (__builtin_cpu_supports("avx2") != 0 && __builtin_cpu_supports("bmi2") != 0));
#else
    const auto leaf1 = GuestCpu::Cpuid(1, 0);
    const auto leaf7 = GuestCpu::Cpuid(7, 0);
    const bool operatingSystemSavesAvx = (leaf1[2] & 0x1c000000u) == 0x1c000000u && (GuestCpu::Xgetbv(0) & 0x6u) == 0x6u;
    Require(features.avx2 == (operatingSystemSavesAvx && (leaf7[1] & 0x20u) != 0 && (leaf7[1] & 0x100u) != 0));
    Require(GuestCpu::Cpuid(0, 0) == (std::array<std::uint32_t, 4>{0x0000000d, 0x756e6547, 0x6c65746e, 0x49656e69}));
    Require(GuestCpu::Cpuid(0x40000000, 0) == GuestCpu::Cpuid(0xd, 0));
    Require(GuestCpu::Cpuid(4, 2)[0] == 0x0c00c143 && GuestCpu::Cpuid(4, 7)[0] == 0x00000121);
    bool rejected = false;
    try {
        static_cast<void>(GuestCpu::Xgetbv(1));
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    Require(rejected);
#endif
    Require(!features.neon);
    WebRtcAvailableCpuFeatures again = _ZN6webrtc23GetAvailableCpuFeaturesEv_nid_postfix();
    Require(again.sse2 == features.sse2 && again.avx2 == features.avx2 && again.neon == features.neon);
    std::printf("sse2=%d avx2=%d neon=%d\n", features.sse2, features.avx2, features.neon);
    return 0;
}
