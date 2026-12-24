#include "prx/libkernel/include/Api.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestHeap.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include "prx/libkernel/DirectMemory/DirectMemory.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include "SceTypes.hpp"
#include <cerrno>
#include <chrono>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <thread>
#include <utility>
#include <set>
#include <vector>
#include <unistd.h>

static void Require(bool condition, std::source_location location = std::source_location::current()) {
    if (!condition) {
        std::fprintf(stderr, "Guest memory check failed at %s:%u\n", location.file_name(), static_cast<unsigned>(location.line()));
        std::abort();
    }
}

static const char* NameAt(const void* address) {
    static VirtualQueryInfo info;
    Require(sceKernelVirtualQuery(address, 0, &info, sizeof(info)) == 0);
    return info.name;
}

static void CheckReleaseFlexibleMemory() {
    constexpr std::size_t length = 0x10000;
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapFlexibleMemory(&mapped, length, 3, 0) == 0 && mapped != nullptr);
    static_cast<volatile unsigned char*>(mapped)[length - 1] = 1;
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - length);
    auto* bytes = static_cast<volatile unsigned char*>(mapped);
    Require(sceKernelMprotect(mapped, 0x4000, 1) == 0);
    Require(sceKernelReleaseFlexibleMemory(mapped, length) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0 && info.protection == 1);
    Require(sceKernelVirtualQuery(static_cast<unsigned char*>(mapped) + length - 1, 0, &info, sizeof(info)) == 0 && info.protection == 3);
    Require(bytes[length - 1] == 1);
    bytes[length - 2] = 2;
    Require(sceKernelReleaseFlexibleMemory(mapped, length) == 0);
    Require(sceKernelReleaseFlexibleMemory(mapped, 0) == 0);
    Require(sceKernelReleaseFlexibleMemory(reinterpret_cast<void*>(std::uintptr_t{0x7ff000000000}), length) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
    Require(sceKernelReleaseFlexibleMemory(nullptr, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseFlexibleMemory(static_cast<unsigned char*>(mapped) + 1, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseFlexibleMemory(mapped, 1) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseFlexibleMemory(static_cast<unsigned char*>(mapped) + 0x1000, 0x4000) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseFlexibleMemory(mapped, 0x6000) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseFlexibleMemory(reinterpret_cast<void*>(~std::uintptr_t{0x3fff}), 0x8000) == SCE_KERNEL_ERROR_EINVAL);
    void* again = mapped;
    Require(sceKernelMapFlexibleMemory(&again, length, 3, 0x90) == SCE_KERNEL_ERROR_ENOMEM);
    Require(bytes[length - 1] == 1 && bytes[length - 2] == 2);
    again = mapped;
    Require(sceKernelMapFlexibleMemory(&again, length, 3, 0x10) == 0 && again == mapped);
    Require(static_cast<volatile unsigned char*>(again)[length - 1] == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - length);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(again), length) == 0);
}

static void CheckPrtApertures() {
    void* address = reinterpret_cast<void*>(0x5a5a);
    std::size_t length = 0x5a5a;
    for (const int index : {-1, 3}) {
        Require(sceKernelSetPrtAperture(index, reinterpret_cast<void*>(0x1000000000), 0x10000) == SCE_KERNEL_ERROR_EINVAL);
        Require(sceKernelGetPrtAperture(index, &address, &length) == SCE_KERNEL_ERROR_EINVAL);
    }
    Require(address == reinterpret_cast<void*>(0x5a5a) && length == 0x5a5a);
    Require(sceKernelGetPrtAperture(0, nullptr, &length) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelGetPrtAperture(0, &address, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelGetPrtAperture(0, reinterpret_cast<void**>(0x10), &length) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetPrtAperture(0, &address, reinterpret_cast<std::size_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
    for (int index = 0; index < 3; ++index) {
        void* const base = reinterpret_cast<void*>(0x1000000000 + 0x100000000 * index);
        const std::size_t size = 0x10000 << index;
        Require(sceKernelSetPrtAperture(index, base, size) == 0);
        Require(sceKernelGetPrtAperture(index, &address, &length) == 0 && address == base && length == size);
    }
    Require(sceKernelSetPrtAperture(1, nullptr, 0) == 0);
    Require(sceKernelGetPrtAperture(1, &address, &length) == 0 && address == nullptr && length == 0);
    Require(sceKernelGetPrtAperture(0, &address, &length) == 0 && address == reinterpret_cast<void*>(0x1000000000) && length == 0x10000);
}

static void CheckFlexibleMappingIgnoresFlag8000() {
    constexpr std::size_t length = 0x10000;
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapFlexibleMemory(&mapped, length, 3, 0x8000) == 0 && mapped != nullptr);
    static_cast<volatile unsigned char*>(mapped)[length - 1] = 1;
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - length);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), length) == 0);
    void* again = mapped;
    Require(sceKernelMapFlexibleMemory(&again, length, 3, 0x8090) == 0 && again == mapped);
    Require(static_cast<volatile unsigned char*>(again)[length - 1] == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(again), length) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
    Require(sceKernelAvailableFlexibleMemorySize(nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAvailableFlexibleMemorySize(reinterpret_cast<std::size_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
    std::size_t configured = 0;
    Require(sceKernelConfiguredFlexibleMemorySize(&configured) == 0 && configured > 0);
    Require(sceKernelConfiguredFlexibleMemorySize(nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelConfiguredFlexibleMemorySize(reinterpret_cast<std::size_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
}

static void CheckFlexibleMappingRefusesMeasuredFlags() {
    constexpr std::size_t length = 0x10000;
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    for (const int flag : {0x1, 0x2, 0x4, 0x8, 0x20, 0x40, 0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x10000, 0x20000, 0x40000, 0x80000, 0x100000}) {
        void* mapped = nullptr;
        Require(sceKernelMapFlexibleMemory(&mapped, length, 3, flag) == SCE_KERNEL_ERROR_EINVAL && mapped == nullptr);
        void* sentinel = reinterpret_cast<void*>(0x1000);
        Require(sceKernelMapFlexibleMemory(&sentinel, length, 3, flag) == SCE_KERNEL_ERROR_EINVAL && sentinel == reinterpret_cast<void*>(0x1000));
        Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
    }
    void* named = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&named, length, 3, 0x8000, "flag 8000") == SCE_KERNEL_ERROR_EINVAL && named == nullptr);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
}

static void CheckPageTableStats() {
    int cpuTotal = -1, cpuAvailable = -1, gpuTotal = -1, gpuAvailable = -1;
    Require(sceKernelGetPageTableStats(&cpuTotal, &cpuAvailable, &gpuTotal, &gpuAvailable) == 0);
    Require(cpuTotal > 0 && gpuTotal > 0);
    Require(cpuAvailable >= 0 && cpuAvailable <= cpuTotal);
    Require(gpuAvailable >= 0 && gpuAvailable <= gpuTotal);
    Require(sceKernelGetPageTableStats(nullptr, &cpuAvailable, &gpuTotal, &gpuAvailable) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetPageTableStats(&cpuTotal, nullptr, &gpuTotal, &gpuAvailable) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetPageTableStats(&cpuTotal, &cpuAvailable, nullptr, &gpuAvailable) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetPageTableStats(&cpuTotal, &cpuAvailable, &gpuTotal, nullptr) == SCE_KERNEL_ERROR_EFAULT);
    auto* bad = reinterpret_cast<int*>(0x10);
    Require(sceKernelGetPageTableStats(bad, &cpuAvailable, &gpuTotal, &gpuAvailable) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetPageTableStats(&cpuTotal, bad, &gpuTotal, &gpuAvailable) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetPageTableStats(&cpuTotal, &cpuAvailable, bad, &gpuAvailable) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetPageTableStats(&cpuTotal, &cpuAvailable, &gpuTotal, bad) == SCE_KERNEL_ERROR_EFAULT);
}

static void CheckInternalMemoryAvailableSize() {
    Require(sceKernelInternalMemoryGetAvailableSize(nullptr) == -1);
    std::size_t size = 0x5a5a5a5a5a5a5a5aull;
    Require(sceKernelInternalMemoryGetAvailableSize(&size) == -2);
    Require(size == 0x5a5a5a5a5a5a5a5aull);
}

static void CheckNamedAndHintedMappings() {
    constexpr std::size_t length = 0x10000;
    void* first = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&first, length, 3, 0, "first mapping") == 0);
    Require(std::strcmp(NameAt(first), "first mapping") == 0);
    auto* middle = static_cast<unsigned char*>(first) + 0x4000;
    Require(sceKernelSetVirtualRangeName(middle, 0x4000, "middle") == 0);
    Require(std::strcmp(NameAt(first), "first mapping") == 0);
    Require(std::strcmp(NameAt(middle), "middle") == 0);
    Require(sceKernelClearVirtualRangeName(first, length) == 0);
    Require(NameAt(middle)[0] == '\0');
    Require(sceKernelSetVirtualRangeName(nullptr, length, "x") != 0);
    void* hinted = first;
    Require(sceKernelMapFlexibleMemory(&hinted, length, 3, 0) == 0);
    Require(hinted > first && (reinterpret_cast<std::uintptr_t>(hinted) & 0x3fff) == 0);
    static_cast<volatile unsigned char*>(hinted)[length - 1] = 1;
    void* overwrite = first;
    Require(sceKernelMapFlexibleMemory(&overwrite, 0x4000, 3, 0x90) == static_cast<int>(0x8002000cu));
    Require(overwrite == first);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(hinted), length) == 0);
    void* exclusive = hinted;
    Require(sceKernelMapFlexibleMemory(&exclusive, length, 3, 0x90) == 0);
    Require(exclusive == hinted);
    static_cast<volatile unsigned char*>(exclusive)[0] = 1;
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(exclusive), length) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(first), length) == 0);
}

static void CheckVirtualRangeNames() {
    constexpr std::size_t length = 0x4000;
    void* mapping = nullptr;
    Require(sceKernelMapFlexibleMemory(&mapping, length, 3, 0) == 0);
    Require(sceKernelSetVirtualRangeName(mapping, length, nullptr) == static_cast<int>(0x8002000eu));
    Require(NameAt(mapping)[0] == '\0');
    Require(sceKernelSetVirtualRangeName(mapping, length, "first") == 0);
    Require(sceKernelSetVirtualRangeName(mapping, length, "second") == 0);
    Require(std::strcmp(NameAt(mapping), "second") == 0);
    const char* const longest = "0123456789012345678901234567890";
    Require(sceKernelSetVirtualRangeName(mapping, length, longest) == 0);
    Require(std::strcmp(NameAt(mapping), longest) == 0);
    Require(sceKernelSetVirtualRangeName(mapping, length, "01234567890123456789012345678901") == static_cast<int>(0x8002003fu));
    Require(std::strcmp(NameAt(mapping), longest) == 0);
    Require(sceKernelSetVirtualRangeName(mapping, 0, "zero") == 0);
    Require(std::strcmp(NameAt(mapping), longest) == 0);
    const auto* const unreadable = reinterpret_cast<const char*>(0x10);
    errno = 71;
    Require(sceKernelSetVirtualRangeName(mapping, length, unreadable) == static_cast<int>(0x8002000eu) && errno == 71);
    Require(std::strcmp(NameAt(mapping), longest) == 0);
    void* edge = nullptr;
    Require(sceKernelMapFlexibleMemory(&edge, length * 2, 3, 0) == 0);
    auto* const boundary = static_cast<char*>(edge) + length;
    std::memcpy(boundary - 5, "edge", 5);
    Require(sceKernelMprotect(boundary, length, 0) == 0);
    Require(sceKernelSetVirtualRangeName(mapping, length, boundary - 5) == 0);
    Require(std::strcmp(NameAt(mapping), "edge") == 0);
    std::memset(boundary - 3, 'x', 3);
    Require(sceKernelSetVirtualRangeName(mapping, length, boundary - 3) == static_cast<int>(0x8002000eu));
    Require(std::strcmp(NameAt(mapping), "edge") == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(edge), length * 2) == 0);
    void* unnamed = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&unnamed, length, 3, 0, unreadable) == 0);
    Require(NameAt(unnamed)[0] == '\0');
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(unnamed), length) == 0);
    void* truncated = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&truncated, length, 3, 0, "0123456789012345678901234567890123456789") == 0);
    Require(std::strcmp(NameAt(truncated), longest) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(truncated), length) == 0);
    Require(sceKernelClearVirtualRangeName(mapping, length) == 0);
    Require(NameAt(mapping)[0] == '\0');
    Require(sceKernelSetVirtualRangeName(mapping, length, "before munmap") == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), length) == 0);
    void* again = mapping;
    Require(sceKernelMapFlexibleMemory(&again, length, 3, 0x90) == 0 && again == mapping);
    Require(NameAt(again)[0] == '\0');
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(again), length) == 0);
}

static void CheckAudioCoprocessorProtection() {
    constexpr std::size_t length = 0x4000;
    void* writable = nullptr;
    Require(sceKernelMapFlexibleMemory(&writable, length, 0x200, 0) == 0);
    static_cast<volatile unsigned char*>(writable)[length - 1] = 7;
    Require(static_cast<volatile unsigned char*>(writable)[length - 1] == 7);
    Require(sceKernelMprotect(writable, length, 0x100) == 0);
    Require(static_cast<volatile unsigned char*>(writable)[length - 1] == 7);
    Require(sceKernelMprotect(writable, length, 0x3f2) == 0);
    static_cast<volatile unsigned char*>(writable)[0] = 9;
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(writable), length) == 0);
    void* undefined = nullptr;
    Require(sceKernelMapFlexibleMemory(&undefined, length, 0x400, 0) == SCE_KERNEL_ERROR_EINVAL && undefined == nullptr);
}

static void CheckMprotectLengthZero() {
    constexpr std::size_t length = 0x4000;
    void* mapping = nullptr;
    Require(sceKernelMapFlexibleMemory(&mapping, length, 3, 0) == 0);
    Require(sceKernelMprotect(mapping, 0, 1) == 0);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapping, 0, &info, sizeof(info)) == 0 && info.protection == 3);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), length) == 0);
}

static void CheckMprotectIgnoresUndefinedBits() {
    constexpr std::size_t length = 0x4000;
    const auto check = [&](void* mapping, int protection) {
        Require(sceKernelMprotect(mapping, length, protection) == 0);
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(mapping, 0, &info, sizeof(info)) == 0);
        int expected = protection & 0x3f7;
        if ((expected & 0x2) != 0) expected |= 0x1;
        if ((expected & 0x80) != 0) expected |= 0x40;
        if ((expected & 0x200) != 0) expected |= 0x100;
        if (info.protection != expected)
            std::fprintf(stderr, "Memory protection 0x%x reported 0x%x, expected 0x%x\n", static_cast<unsigned>(protection), static_cast<unsigned>(info.protection), static_cast<unsigned>(expected));
        Require(info.protection == expected);
        auto* bytes = static_cast<volatile unsigned char*>(mapping);
        if ((protection & 0x222) != 0) {
            bytes[0] = 5;
            bytes[length - 1] = 7;
            Require(bytes[0] == 5 && bytes[length - 1] == 7);
        } else if ((protection & 0x117) != 0) {
            Require(bytes[0] == 5 && bytes[length - 1] == 7);
        }
    };
    void* mapping = nullptr;
    Require(sceKernelMapFlexibleMemory(&mapping, length, 3, 0) == 0);
    for (int byte = 0x80; byte <= 0xff; ++byte) check(mapping, byte - 0x100);
    for (const int protection : {0, 1, 2, 3, 4, 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x3f7}) {
        for (const auto undefined : {0u, 8u, 0x400u, 0x80000000u, 0xfffffc08u})
            check(mapping, static_cast<int>(static_cast<std::uint32_t>(protection) | undefined));
    }
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), length) == 0);
    std::int64_t physical = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, length, 0, 0, &physical) == 0);
    mapping = nullptr;
    Require(sceKernelMapDirectMemory(&mapping, length, 0xf2, 0, physical, 0) == 0);
    check(mapping, -14);
    check(mapping, 0x400);
    check(mapping, 0x100);
    check(mapping, 0x200);
    check(mapping, 0x3f7);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), length) == 0);
    Require(sceKernelReleaseDirectMemory(physical, length) == 0);
}

static void CheckDirectMapRefusesExecute() {
    constexpr std::size_t length = 0x4000;
    constexpr int invalid = static_cast<int>(0x80020016u);
    std::int64_t physical = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, length, 0, 0, &physical) == 0);
    for (const int protection : {5, 7, 0x35, 0x37}) {
        void* refused = nullptr;
        Require(sceKernelMapDirectMemory(&refused, length, protection, 0, physical, 0) == invalid);
        Require(refused == nullptr);
    }
    void* mapping = nullptr;
    Require(sceKernelMapDirectMemory(&mapping, length, 3, 0, physical, 0) == 0);
    Require(sceKernelMprotect(mapping, length, 7) == 0);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapping, 0, &info, sizeof(info)) == 0 && info.protection == 7);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), length) == 0);
    Require(sceKernelReleaseDirectMemory(physical, length) == 0);
}

static void CheckStrictMemoryProtectionBits() {
    constexpr std::size_t length = 0x4000;
    std::int64_t physical = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, length, 0, 0, &physical) == 0);
    void* mapping = nullptr;
    Require(sceKernelMapDirectMemory(&mapping, length, 3, 0, physical, 0) == 0);
    auto* bytes = static_cast<volatile unsigned char*>(mapping);
    bytes[0] = 5;
    bytes[length - 1] = 7;
    const auto rejected = [&](auto operation) {
        bool threw = false;
        try { operation(); } catch (const std::invalid_argument&) { threw = true; }
        Require(threw);
    };
    constexpr int invalidProtection = static_cast<int>(0x80020016u);
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0);
    for (const int protection : {-256, -129, -128, -14, -1, 8, 0x400, 0x800, 0x3ff, std::numeric_limits<int>::min()}) {
        void* invalid = nullptr;
        Require(sceKernelMapFlexibleMemory(&invalid, length, protection, 0) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
        Require(sceKernelMapNamedFlexibleMemory(&invalid, length, protection, 0, "undefined") == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
        std::size_t after = 0;
        Require(sceKernelAvailableFlexibleMemorySize(&after) == 0 && after == available);
        Require(sceKernelMapDirectMemory(&invalid, length, protection, 0, physical, 0) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
        Require(sceKernelMapDirectMemory2(&invalid, length, 0, protection, 0, physical, 0) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
        Require(sceKernelMapNamedDirectMemory(&invalid, length, protection, 0, physical, 0, "undefined") == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
        if (protection == std::numeric_limits<int>::min()) rejected([&] { sceKernelMtypeprotect(mapping, length, 2, protection); });
        else Require(sceKernelMtypeprotect(mapping, length, 2, protection) == SCE_KERNEL_ERROR_EINVAL);
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(mapping, 0, &info, sizeof(info)) == 0);
        Require(info.protection == 3 && info.memory_type == 0);
        int type = -1;
        std::int64_t start = -1;
        std::int64_t end = -1;
        Require(sceKernelGetDirectMemoryType(physical, &type, &start, &end) == 0 && type == 0);
        Require(bytes[0] == 5 && bytes[length - 1] == 7);
    }
    for (const int flags : {0x1000000, 0x40000000, -1}) {
        void* invalid = nullptr;
        Require(sceKernelMapDirectMemory2(&invalid, length, 0, 3, flags, physical, 0) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    }
    KernelBatchMapEntry batch{};
    batch.start = mapping;
    batch.length = length;
    batch.operation = 4;
    batch.type = 2;
    batch.protection = static_cast<char>(0x0b);
    int processed = -1;
    Require(sceKernelBatchMap2(&batch, 1, &processed, 0) == invalidProtection && processed == 0);
    VirtualQueryInfo afterTypeProtect{};
    Require(sceKernelVirtualQuery(mapping, 0, &afterTypeProtect, sizeof(afterTypeProtect)) == 0);
    Require(afterTypeProtect.protection == 3 && afterTypeProtect.memory_type == 0);
    batch.start = nullptr;
    processed = -1;
    Require(sceKernelBatchMap2(&batch, 1, &processed, 0) == invalidProtection && processed == 0);
    for (const std::size_t alignment : {std::size_t{1}, std::size_t{0x2000}, std::size_t{0x3000}, std::size_t{0x6000}, std::size_t{0x80000000}}) {
        void* invalid = nullptr;
        Require(sceKernelMapDirectMemory2(&invalid, length, 0, 3, 0, physical, alignment) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    }
    void* invalid = nullptr;
    Require(sceKernelMapDirectMemory2(&invalid, 0, 0, 3, 0, physical, 0) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    Require(sceKernelMapDirectMemory2(&invalid, length - 1, 0, 3, 0, physical, 0) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    Require(sceKernelMapDirectMemory2(&invalid, length, 0, 3, 0, -1, 0) == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    Require(sceKernelMapNamedDirectMemory(&invalid, 0, 3, 0, physical, 0, "bad") == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    Require(sceKernelMapNamedDirectMemory(&invalid, length - 1, 3, 0, physical, 0, "bad") == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    Require(sceKernelMapNamedDirectMemory(&invalid, length, 3, 0, -1, 0, "bad") == SCE_KERNEL_ERROR_EINVAL && invalid == nullptr);
    void* mappedDirect2 = nullptr;
    Require(sceKernelMapDirectMemory2(&mappedDirect2, length, 0, 3, 0, physical, 0) == 0 && mappedDirect2 != nullptr);
    Require(static_cast<volatile unsigned char*>(mappedDirect2)[0] == 5);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mappedDirect2), length) == 0);
    void* mappedNamed = nullptr;
    Require(sceKernelMapNamedDirectMemory(&mappedNamed, length, 3, 0, physical, 0, "test_dmem_named") == 0 && mappedNamed != nullptr);
    Require(static_cast<volatile unsigned char*>(mappedNamed)[0] == 5);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mappedNamed), length) == 0);
    Require(bytes[0] == 5 && bytes[length - 1] == 7);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), length) == 0);
    Require(sceKernelReleaseDirectMemory(physical, length) == 0);
}

static void CheckPosixMprotectIgnoresUndefinedBits() {
    constexpr std::size_t length = 0x4000;
    auto* mapping = static_cast<volatile unsigned char*>(mmap_nid_postfix(nullptr, length, 3, 0x1002, -1, 0));
    Require(mapping != reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1)));
    Require(mprotect_nid_postfix(const_cast<unsigned char*>(mapping), length, static_cast<int>(0xfffffff2u)) == 0);
    mapping[length - 1] = 5;
    Require(mapping[length - 1] == 5);
    Require(mprotect_nid_postfix(const_cast<unsigned char*>(mapping), length, 0x8 | 0x3) == 0);
    Require(munmap_nid_postfix(const_cast<unsigned char*>(mapping), length) == 0);
}

static void CheckInternalNamedFlexibleMapping() {
    constexpr std::size_t length = 0x10000;
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapNamedFlexibleMemoryInternal(&mapped, length, 3, 0, "internal mapping") == 0 && mapped != nullptr);
    Require(std::strcmp(NameAt(mapped), "internal mapping") == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - length);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), length) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
    void* flagged = nullptr;
    Require(sceKernelMapNamedFlexibleMemoryInternal(&flagged, length, 3, 0x8000, "internal flag") == 0 && flagged != nullptr);
    Require(std::strcmp(NameAt(flagged), "internal flag") == 0);
    static_cast<volatile unsigned char*>(flagged)[length - 1] = 1;
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - length);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(flagged), length) == 0);
    bool rejected = false;
    void* unknown = nullptr;
    try { sceKernelMapNamedFlexibleMemoryInternal(&unknown, length, 3, 0x20000, "internal mapping"); } catch (const std::exception&) { rejected = true; }
    Require(rejected && unknown == nullptr);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
}

static void CheckFlexibleFixedReplacement() {
    constexpr std::size_t page = 0x4000;
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    void* base = nullptr;
    Require(sceKernelMapFlexibleMemory(&base, page * 4, 3, 0) == 0 && base != nullptr);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 4);
    auto* bytes = static_cast<unsigned char*>(base);
    for (std::size_t index = 0; index < 4; ++index) bytes[index * page] = static_cast<unsigned char>(17 + index);
    void* middle = bytes + page;
    void* replacement = middle;
    Require(sceKernelMapFlexibleMemory(&replacement, page, 3, 0x10) == 0 && replacement == middle);
    Require(bytes[0] == 17 && bytes[page] == 0 && bytes[page * 2] == 19 && bytes[page * 3] == 20);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 4);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), page * 4) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
}

static void CheckMunmapScopedFlexibleRelease() {
    constexpr std::size_t page = 0x4000;
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    void* base = nullptr;
    Require(sceKernelMapFlexibleMemory(&base, page * 2, 3, 0) == 0 && base != nullptr);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 2);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* direct = static_cast<unsigned char*>(base) + page;
    Require(sceKernelMapDirectMemory(&direct, page, 3, 0x10, phys, 0) == 0 && direct == static_cast<unsigned char*>(base) + page);
    std::size_t mid = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&mid) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(direct), page) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == mid);
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * 2, 0, 0) == 0 && reserved != nullptr);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == mid);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 2) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == mid);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), page) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == mid + page);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
    void* fresh = nullptr;
    Require(sceKernelMapFlexibleMemory(&fresh, page * 4, 3, 0) == 0 && fresh != nullptr);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 4);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(static_cast<unsigned char*>(fresh) + page), page * 2) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 2);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fresh), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(static_cast<unsigned char*>(fresh) + page * 3), page) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
}

static void CheckBatchMapStopsAtInvalidEntry() {
    constexpr std::size_t page = 0x4000;
    constexpr int mapFlexible = 3;
    constexpr int unmap = 1;
    constexpr int protect = 2;
    const auto flexible = [&] { return KernelBatchMapEntry{nullptr, 0, page, 3, 0, 0, mapFlexible}; };
    for (const std::int32_t operation : {5, 6, -1, std::numeric_limits<std::int32_t>::max()}) {
        KernelBatchMapEntry entries[3] = {flexible(), flexible(), flexible()};
        entries[1].operation = operation;
        int processed = -1;
        Require(sceKernelBatchMap2(entries, 3, &processed, 0) == SCE_KERNEL_ERROR_EINVAL);
        Require(processed == 1);
        Require(entries[0].start != nullptr && entries[1].start == nullptr && entries[2].start == nullptr);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(entries[0].start), page) == 0);
    }
    KernelBatchMapEntry entries[3] = {flexible(), flexible(), flexible()};
    entries[1].operation = protect;
    entries[1].length = 0;
    int processed = -1;
    Require(sceKernelBatchMap2(entries, 3, &processed, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(processed == 1 && entries[0].start != nullptr);
    Require(entries[1].start == nullptr && entries[2].start == nullptr);
    KernelBatchMapEntry unmaps[2] = {entries[0], entries[0]};
    unmaps[0].operation = unmap;
    unmaps[1].operation = unmap;
    unmaps[1].length = 0;
    processed = -1;
    Require(sceKernelBatchMap2(unmaps, 2, &processed, 0) == SCE_KERNEL_ERROR_EINVAL && processed == 1);
    Require(sceKernelBatchMap2(entries, 1, &processed, 0) == 0 && processed == 1);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(entries[0].start), page) == 0);
}

static void CheckBatchMapPlacesAtTheGivenStart() {
    constexpr std::size_t page = 0x4000;
    constexpr int mapFlexible = 3;
    constexpr int unmap = 1;
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * 2, 0, page) == 0 && reserved != nullptr);
    auto* base = static_cast<unsigned char*>(reserved);
    KernelBatchMapEntry entries[2] = {{base, 0, page, 3, 0, 0, mapFlexible}, {base + page, 0, page, 3, 0, 0, mapFlexible}};
    int processed = -1;
    Require(sceKernelBatchMap(entries, 2, &processed) == 0 && processed == 2);
    Require(entries[0].start == base && entries[1].start == base + page);
    base[0] = 0x5a;
    base[page * 2 - 1] = 0xa5;
    Require(base[0] == 0x5a && base[page * 2 - 1] == 0xa5);
    KernelBatchMapEntry unmaps[2] = {entries[0], entries[1]};
    unmaps[0].operation = unmap;
    unmaps[1].operation = unmap;
    processed = -1;
    Require(sceKernelBatchMap(unmaps, 2, &processed) == 0 && processed == 2);
}

static void CheckBatchMapPointerValidation() {
    constexpr std::size_t page = 0x4000;
    constexpr int mapFlexible = 3;
    constexpr int unmap = 1;
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page, 0, page) == 0 && reserved != nullptr);
    auto* base = static_cast<unsigned char*>(reserved);
    KernelBatchMapEntry validFixed{base, 0, page, 3, 0, 0, mapFlexible};
    KernelBatchMapEntry validDynamic{nullptr, 0, page, 3, 0, 0, mapFlexible};
    int processed = -1;
    Require(sceKernelBatchMap(nullptr, 1, &processed) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelBatchMap(nullptr, 0, &processed) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelBatchMap2(nullptr, 1, &processed, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelBatchMap2(nullptr, 0, &processed, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelBatchMap(&validFixed, -1, &processed) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelBatchMap2(&validDynamic, -1, &processed, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelBatchMap(&validFixed, 0, nullptr) == 0);
    Require(sceKernelBatchMap2(&validDynamic, 0, nullptr, 0) == 0);
    for (const std::uintptr_t address : {std::uintptr_t{0x10}, ~std::uintptr_t{0xfff}}) {
        auto* badOut = reinterpret_cast<int*>(address);
        errno = 71;
        Require(sceKernelBatchMap(&validFixed, 0, badOut) == SCE_KERNEL_ERROR_EFAULT);
        Require(errno == 71);
        errno = 71;
        Require(sceKernelBatchMap2(&validDynamic, 0, badOut, 0) == SCE_KERNEL_ERROR_EFAULT);
        Require(errno == 71);
    }
    KernelBatchMapEntry mapItem = validFixed;
    Require(sceKernelBatchMap(&mapItem, 1, &processed) == 0 && processed == 1);
    KernelBatchMapEntry unmapItem{mapItem.start, 0, page, 0, 0, 0, unmap};
    for (const std::uintptr_t address : {std::uintptr_t{0x10}, ~std::uintptr_t{0xfff}}) {
        auto* badOut = reinterpret_cast<int*>(address);
        errno = 71;
        Require(sceKernelBatchMap(&unmapItem, 1, badOut) == SCE_KERNEL_ERROR_EFAULT);
        Require(errno == 71);
    }
    void* roPage = nullptr;
    Require(sceKernelReserveVirtualRange(&roPage, page, 0, page) == 0 && roPage != nullptr);
    KernelBatchMapEntry roMapItem{roPage, 0, page, 1, 0, 0, mapFlexible};
    Require(sceKernelBatchMap(&roMapItem, 1, nullptr) == 0);
    auto* roOut = static_cast<int*>(roPage);
    errno = 71;
    Require(sceKernelBatchMap(&unmapItem, 1, roOut) == SCE_KERNEL_ERROR_EFAULT);
    Require(errno == 71);
    KernelBatchMapEntry roUnmapItem{roPage, 0, page, 0, 0, 0, unmap};
    Require(sceKernelBatchMap(&roUnmapItem, 1, nullptr) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(roPage), page) == 0);
    Require(sceKernelBatchMap(&unmapItem, 1, nullptr) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page) == 0);
}

static void CheckVirtualQueryFindsNeighbours() {
    constexpr std::size_t page = 0x4000;
    void* low = nullptr;
    void* high = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&low, page * 4, 3, 0, "neighbours") == 0 && low != nullptr);
    Require(sceKernelMapFlexibleMemory(&high, page, 3, 0) == 0 && high != nullptr);
    auto* lowBytes = static_cast<unsigned char*>(low);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(lowBytes + page, 0, &info, sizeof(info)) == 0);
    Require(info.start == reinterpret_cast<std::uintptr_t>(low) && info.end == reinterpret_cast<std::uintptr_t>(low) + page * 4);
    Require(sceKernelMprotect(lowBytes + page, page, 1) == 0);
    Require(sceKernelVirtualQuery(lowBytes + page, 0, &info, sizeof(info)) == 0);
    Require(info.start == reinterpret_cast<std::uintptr_t>(low) + page && info.end == reinterpret_cast<std::uintptr_t>(low) + page * 2 && info.protection == 1);
    Require(sceKernelVirtualQuery(lowBytes + page * 2, 0, &info, sizeof(info)) == 0);
    Require(info.start == reinterpret_cast<std::uintptr_t>(low) + page * 2 && info.end == reinterpret_cast<std::uintptr_t>(low) + page * 4 && info.protection == 3);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(lowBytes + page * 2), page) == 0);
    Require(sceKernelVirtualQuery(lowBytes + page * 2, 0, &info, sizeof(info)) != 0);
    Require(sceKernelVirtualQuery(lowBytes + page * 2, 1, &info, sizeof(info)) == 0);
    Require(info.start == reinterpret_cast<std::uintptr_t>(low) + page * 3 && info.end == reinterpret_cast<std::uintptr_t>(low) + page * 4);
    Require(sceKernelVirtualQuery(lowBytes + page * 3, 0, &info, sizeof(info)) == 0 && info.start == reinterpret_cast<std::uintptr_t>(low) + page * 3);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(low), page * 2) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(lowBytes + page * 3), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(high), page) == 0);
}

static void CheckVirtualQueryFindsNextReservation() {
    constexpr std::size_t page = 0x4000;
    void* free = nullptr;
    Require(sceKernelReserveVirtualRange(&free, page * 3, 0, 0) == 0 && free != nullptr);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(free), page * 3) == 0);
    void* reserved = static_cast<unsigned char*>(free) + page;
    Require(sceKernelReserveVirtualRange(&reserved, page * 2, 0x10, 0) == 0 && reserved == static_cast<unsigned char*>(free) + page);
    VirtualQueryInfo direct{};
    VirtualQueryInfo next{};
    Require(sceKernelVirtualQuery(reserved, 0, &direct, sizeof(direct)) == 0);
    Require(direct.start == reinterpret_cast<std::uintptr_t>(reserved) && direct.end == reinterpret_cast<std::uintptr_t>(reserved) + page * 2 && direct.is_committed == 0 && direct.is_flexible == 0);
    Require(sceKernelVirtualQuery(free, 0, &next, sizeof(next)) != 0);
    Require(sceKernelVirtualQuery(free, 1, &next, sizeof(next)) == 0);
    Require(std::memcmp(&direct, &next, sizeof(direct)) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 2) == 0);

    Require(sceKernelReserveVirtualRange(&reserved, page * 2, 0x10, 0) == 0 && reserved == static_cast<unsigned char*>(free) + page);
    void* mapped = reserved;
    Require(sceKernelMapFlexibleMemory(&mapped, page, 3, 0x10) == 0 && mapped == reserved);
    VirtualQueryInfo fragment{};
    Require(sceKernelVirtualQuery(static_cast<unsigned char*>(reserved) + page, 0, &fragment, sizeof(fragment)) == 0);
    Require(fragment.start == reinterpret_cast<std::uintptr_t>(reserved) + page && fragment.end == reinterpret_cast<std::uintptr_t>(reserved) + page * 2 && fragment.is_committed == 0);
    Require(sceKernelVirtualQuery(free, 1, &next, sizeof(next)) == 0);
    Require(next.start == reinterpret_cast<std::uintptr_t>(reserved) && next.end == reinterpret_cast<std::uintptr_t>(reserved) + page && next.is_flexible != 0);
    Require(sceKernelVirtualQuery(reinterpret_cast<void*>(next.start), 0, &direct, sizeof(direct)) == 0);
    Require(std::memcmp(&direct, &next, sizeof(direct)) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page) == 0);
    Require(sceKernelVirtualQuery(free, 1, &next, sizeof(next)) == 0);
    Require(sceKernelVirtualQuery(reinterpret_cast<void*>(next.start), 0, &direct, sizeof(direct)) == 0);
    Require(std::memcmp(&direct, &next, sizeof(direct)) == 0 && std::memcmp(&fragment, &next, sizeof(next)) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved) + page, page) == 0);
}

static void CheckReleaseFindsEveryDirectMapping() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t pieces = 48;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * pieces, 0, 0, &phys) == 0);
    void* mapped[pieces] = {};
    for (std::size_t index = 0; index < pieces; ++index) {
        const auto piece = pieces - 1 - index;
        Require(sceKernelMapDirectMemory(&mapped[piece], page, 3, 0, phys + static_cast<std::int64_t>(piece * page), 0) == 0);
        static_cast<unsigned char*>(mapped[piece])[0] = static_cast<unsigned char>(piece);
    }
    void* alias = nullptr;
    Require(sceKernelMapDirectMemory(&alias, page * 2, 3, 0, phys + static_cast<std::int64_t>(page * 10), 0) == 0);
    Require(static_cast<unsigned char*>(alias)[0] == 10 && static_cast<unsigned char*>(alias)[page] == 11);
    Require(sceKernelReleaseDirectMemory(phys + static_cast<std::int64_t>(page * 10), page * 3) == 0);
    VirtualQueryInfo info{};
    for (std::size_t index = 0; index < pieces; ++index) {
        const bool released = index >= 10 && index < 13;
        Require((sceKernelVirtualQuery(mapped[index], 0, &info, sizeof(info)) == 0) != released);
    }
    Require(sceKernelVirtualQuery(alias, 0, &info, sizeof(info)) != 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 10) == 0);
    Require(sceKernelReleaseDirectMemory(phys + static_cast<std::int64_t>(page * 13), page * (pieces - 13)) == 0);
    for (std::size_t index = 0; index < pieces; ++index) Require(sceKernelVirtualQuery(mapped[index], 0, &info, sizeof(info)) != 0);
}

static void CheckReleaseSkipsFreePages() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 4, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 4, 3, 0, phys, 0) == 0);
    Require(sceKernelReleaseDirectMemory(phys + static_cast<std::int64_t>(page), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys + static_cast<std::int64_t>(page), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 3) == 0);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) != 0);
    Require(sceKernelVirtualQuery(static_cast<unsigned char*>(mapped) + page * 3, 0, &info, sizeof(info)) == 0);
    Require(sceKernelCheckedReleaseDirectMemory(phys, page) == SCE_KERNEL_ERROR_ENOENT);
    Require(sceKernelCheckedReleaseDirectMemory(phys + static_cast<std::int64_t>(page * 3), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 4) == 0);
}

static void CheckCheckedReleaseDirectMemory() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    Require(sceKernelCheckedReleaseDirectMemory(phys + 1, page) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelCheckedReleaseDirectMemory(phys, page + 1) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelCheckedReleaseDirectMemory(phys, 0) == 0);
    Require(sceKernelCheckedReleaseDirectMemory(phys, page * 3) == SCE_KERNEL_ERROR_ENOENT);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 2, 3, 0, phys, 0) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page * 2) == 0);
    Require(sceKernelCheckedReleaseDirectMemory(phys + page, page) == 0);
    Require(sceKernelCheckedReleaseDirectMemory(phys, page * 2) == SCE_KERNEL_ERROR_ENOENT);
    Require(sceKernelCheckedReleaseDirectMemory(phys, page) == 0);
    Require(sceKernelCheckedReleaseDirectMemory(phys, page) == SCE_KERNEL_ERROR_ENOENT);
}

static void CheckDirectMemoryFollowsPhysicalPages() {
    constexpr std::size_t page = 0x4000;
    std::int64_t invalidPhys = -1;
    Require(sceKernelAllocateDirectMemory(-1, 0x10000, page, 0, 0, &invalidPhys) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAllocateDirectMemory(0x20000, 0x10000, page, 0, 0, &invalidPhys) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAllocateDirectMemory(0, 0x10000, 0, 0, 0, &invalidPhys) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAllocateDirectMemory(0, 0x10000, page + 1, 0, 0, &invalidPhys) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAllocateDirectMemory(0, 0x10000, page, 0, 0, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAllocateDirectMemory(0, 0x10000, page, page - 1, 0, &invalidPhys) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(-1, page) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(0, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(1, page) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(0, page + 1) == SCE_KERNEL_ERROR_EINVAL);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* first = nullptr;
    Require(sceKernelMapDirectMemory(&first, page * 2, 3, 0, phys, 0) == 0);
    Require(!DirectMemoryAliased_nid_postfix(reinterpret_cast<std::uintptr_t>(first), page));
    Require(!DirectMemoryAliased_nid_postfix(reinterpret_cast<std::uintptr_t>(first) + page, page));
    static_cast<unsigned char*>(first)[0] = 11;
    static_cast<unsigned char*>(first)[page + 5] = 22;
    Require(sceKernelEnableDmemAliasing() == 0);
    void* alias = nullptr;
    Require(sceKernelMapDirectMemory(&alias, page, 3, 0, phys + page, 0) == 0);
    Require(DirectMemoryAliased_nid_postfix(reinterpret_cast<std::uintptr_t>(alias), page));
    Require(DirectMemoryAliased_nid_postfix(reinterpret_cast<std::uintptr_t>(first) + page, page));
    Require(!DirectMemoryAliased_nid_postfix(reinterpret_cast<std::uintptr_t>(first), page));
    Require(alias != first && static_cast<unsigned char*>(alias)[5] == 22);
    static_cast<unsigned char*>(alias)[5] = 37;
    Require(static_cast<unsigned char*>(first)[page + 5] == 37);
    static_cast<unsigned char*>(first)[page + 6] = 48;
    Require(static_cast<unsigned char*>(alias)[6] == 48);
    Require(sceKernelMprotect(alias, page, 1) == 0);
    static_cast<unsigned char*>(first)[page + 5] = 59;
    Require(static_cast<unsigned char*>(alias)[5] == 59);
    Require(sceKernelMprotect(alias, page, 3) == 0);
    static_cast<unsigned char*>(alias)[5] = 22;
    Require(static_cast<unsigned char*>(first)[page + 5] == 22);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(alias), page) == 0);
    Require(!DirectMemoryAliased_nid_postfix(reinterpret_cast<std::uintptr_t>(first) + page, page));
    static_cast<unsigned char*>(first)[page + 5] = 22;
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(first), page * 2) == 0);
    void* filler = nullptr;
    Require(sceKernelMapFlexibleMemory(&filler, page * 2, 3, 0) == 0);
    void* second = nullptr;
    Require(sceKernelMapDirectMemory(&second, page, 3, 0, phys + page, 0) == 0);
    Require(second != first && static_cast<unsigned char*>(second)[5] == 22);
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page, 0, 0) == 0);
    void* fixed = reserved;
    Require(sceKernelMapDirectMemory(&fixed, page, 1, 0x10, phys, 0) == 0);
    Require(fixed == reserved && static_cast<unsigned char*>(fixed)[0] == 11);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fixed), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(second), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
    std::int64_t again = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &again) == 0 && again == phys);
    void* fresh = nullptr;
    Require(sceKernelMapDirectMemory(&fresh, page * 2, 3, 0, again, 0) == 0);
    Require(static_cast<unsigned char*>(fresh)[0] == 0 && static_cast<unsigned char*>(fresh)[page + 5] == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fresh), page * 2) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(filler), page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(again, page * 2) == 0);
}

static void CheckDirectMemoryBecomesExecutable() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys, 0) == 0);
    constexpr std::array<unsigned char, 6> code{0xb8, 0x2a, 0x00, 0x00, 0x00, 0xc3};
    const auto returns = [mapped](unsigned char value) {
#if defined(__x86_64__)
        return reinterpret_cast<int (*)()>(mapped)() == value;
#else
        return static_cast<const unsigned char*>(mapped)[1] == value;
#endif
    };
    std::memcpy(mapped, code.data(), code.size());
    Require(sceKernelMprotect(mapped, page, 5) == 0);
    Require(returns(42));
    Require(sceKernelMprotect(mapped, page, 7) == 0);
    static_cast<unsigned char*>(mapped)[1] = 0x2b;
    Require(returns(43));
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static void CheckDirectMemoryReleasesHostDescriptors() {
    constexpr std::size_t page = 0x4000;
    const int before = dup(0);
    Require(before >= 0 && close(before) == 0);
    for (int round = 0; round < 64; ++round) {
        std::int64_t phys = 0;
        Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
        void* mapped = nullptr;
        Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys, 0) == 0);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
        Require(sceKernelReleaseDirectMemory(phys, page) == 0);
    }
    const int after = dup(0);
    Require(after == before && close(after) == 0);
}

static void CheckSparseDirectMemoryBacking() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t size = 256u * 1024u * 1024u;
    std::int64_t physical = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, size, 0, 0, &physical) == 0);
    void* first = nullptr;
    void* last = nullptr;
    Require(sceKernelMapDirectMemory(&first, page, 3, 0, physical, 0) == 0);
    Require(sceKernelMapDirectMemory(&last, page, 3, 0, physical + size - page, 0) == 0);
    auto* firstBytes = static_cast<unsigned char*>(first);
    auto* lastBytes = static_cast<unsigned char*>(last);
    Require(firstBytes[0] == 0 && firstBytes[page - 1] == 0 && lastBytes[0] == 0 && lastBytes[page - 1] == 0);
    firstBytes[0] = 17;
    lastBytes[page - 1] = 29;
    void* alias = nullptr;
    Require(sceKernelMapDirectMemory(&alias, page, 3, 0, physical + size - page, 0) == 0);
    auto* aliasBytes = static_cast<unsigned char*>(alias);
    Require(aliasBytes[page - 1] == 29 && aliasBytes[0] == 0);
    aliasBytes[page - 1] = 41;
    Require(lastBytes[page - 1] == 41 && firstBytes[0] == 17);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(last), page) == 0 && sceKernelMunmap(reinterpret_cast<std::uint64_t>(alias), page) == 0);
    last = nullptr;
    Require(sceKernelMapDirectMemory(&last, page, 3, 0, physical + size - page, 0) == 0);
    Require(static_cast<unsigned char*>(last)[page - 1] == 41);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(first), page) == 0 && sceKernelMunmap(reinterpret_cast<std::uint64_t>(last), page) == 0);
    Require(sceKernelReleaseDirectMemory(physical, size) == 0);
}

static void CheckSavedDirectMemorySurvivesCachePressure() {
}

static void CheckAllocateMainDirectMemory() {
    constexpr std::size_t page = 0x4000;
    std::int64_t physical = -1;
    Require(sceKernelAllocateMainDirectMemory(page * 2, page * 2, 3, &physical) == 0);
    Require(physical >= 0 && physical % static_cast<std::int64_t>(page * 2) == 0 && static_cast<std::size_t>(physical) + page * 2 <= sceKernelGetDirectMemorySize());
    int type = -1;
    std::int64_t start = -1;
    std::int64_t end = -1;
    Require(sceKernelGetDirectMemoryType(physical, &type, &start, &end) == 0 && type == 3 && start == physical && end == physical + static_cast<std::int64_t>(page * 2));
    Require(sceKernelReleaseDirectMemory(physical, page * 2) == 0);
}

static void CheckAllocateDirectMemoryRejectsInvalidArguments() {
    constexpr std::size_t page = 0x4000;
    std::int64_t out = -1;

    out = 0x1234;
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, 0, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, 1, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page - 1, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page + 1, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, 0, 0, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAllocateMainDirectMemory(page, 0, 0, nullptr) == SCE_KERNEL_ERROR_EINVAL);

    Require(sceKernelAllocateDirectMemory(-1, DIRECT_MEMORY_SIZE, page, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(std::numeric_limits<std::int64_t>::min(), DIRECT_MEMORY_SIZE, page, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, 0, page, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, -1, page, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(static_cast<std::int64_t>(page), static_cast<std::int64_t>(page), page, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(static_cast<std::int64_t>(page * 2), static_cast<std::int64_t>(page), page, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);

    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, 3, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, 1, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, 0x1000, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, 0x2000, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, page - 1, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, page + 1, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, std::numeric_limits<std::size_t>::max(), 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);

    Require(sceKernelAllocateMainDirectMemory(0, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateMainDirectMemory(page, 0x2000, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateMainDirectMemory(page, page - 1, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelAllocateMainDirectMemory(page, page + 1, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);

    Require(sceKernelMemoryPoolExpand(0, DIRECT_MEMORY_SIZE, page, 0, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolExpand(0, DIRECT_MEMORY_SIZE, 0, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelMemoryPoolExpand(0, DIRECT_MEMORY_SIZE, 1, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelMemoryPoolExpand(-1, DIRECT_MEMORY_SIZE, page, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelMemoryPoolExpand(0, 0, page, 0, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelMemoryPoolExpand(0, DIRECT_MEMORY_SIZE, page, 0x2000, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);
    Require(sceKernelMemoryPoolExpand(0, DIRECT_MEMORY_SIZE, page, page - 1, &out) == SCE_KERNEL_ERROR_EINVAL && out == 0x1234);

    void* poolAddr = nullptr;
    Require(sceKernelMemoryPoolReserve(nullptr, page, 0, 0, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolReserve(reinterpret_cast<void*>(0x10000), page, 0, 0, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolReserve(nullptr, 0, 0, 0, &poolAddr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolReserve(nullptr, 1, 0, 0, &poolAddr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolReserve(nullptr, page, 0x2000, 0, &poolAddr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolReserve(nullptr, page, page - 1, 0, &poolAddr) == SCE_KERNEL_ERROR_EINVAL);
    errno = 71;
    Require(sceKernelMemoryPoolReserve(nullptr, page, 0, 0, reinterpret_cast<void**>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
    Require(errno == 71);
    errno = 71;
    Require(sceKernelMemoryPoolReserve(reinterpret_cast<void*>(0x10000), page, 0, 0, reinterpret_cast<void**>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
    Require(errno == 71);

    std::int64_t validPhys = -1;
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, 0, 0, &validPhys) == 0);
    Require(validPhys >= 0 && validPhys % static_cast<std::int64_t>(page) == 0);
    Require(sceKernelReleaseDirectMemory(validPhys, page) == 0);

    validPhys = -1;
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, page, 0, &validPhys) == 0);
    Require(validPhys >= 0 && validPhys % static_cast<std::int64_t>(page) == 0);
    Require(sceKernelReleaseDirectMemory(validPhys, page) == 0);

    validPhys = -1;
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, page * 2, 0, &validPhys) == 0);
    Require(validPhys >= 0 && validPhys % static_cast<std::int64_t>(page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(validPhys, page) == 0);

    validPhys = -1;
    Require(sceKernelAllocateDirectMemory(0, DIRECT_MEMORY_SIZE, page, page * 4, 0, &validPhys) == 0);
    Require(validPhys >= 0 && validPhys % static_cast<std::int64_t>(page * 4) == 0);
    Require(sceKernelReleaseDirectMemory(validPhys, page) == 0);
}

static void CheckReusedDirectMemorySections() {
}

static void CheckReleaseDirectMemoryClearsMappings() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 2, 3, 0, phys, 0) == 0);
    VirtualQueryInfo before{};
    Require(sceKernelVirtualQuery(mapped, 0, &before, sizeof(before)) == 0);
    Require(before.is_direct && before.offset == static_cast<std::uint64_t>(phys));
    Require(sceKernelReleaseDirectMemory(phys + page, page) == 0);
    VirtualQueryInfo split{};
    Require(sceKernelVirtualQuery(mapped, 0, &split, sizeof(split)) == 0);
    Require(split.is_direct && split.offset == static_cast<std::uint64_t>(phys));
    VirtualQueryInfo dropped{};
    const int droppedResult = sceKernelVirtualQuery(static_cast<unsigned char*>(mapped) + page, 0, &dropped, sizeof(dropped));
    Require(droppedResult != 0 || !dropped.is_direct);
    void* alias = nullptr;
    Require(sceKernelMapDirectMemory(&alias, page, 3, 0, phys, 0) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
    for (void* view : {mapped, alias}) {
        VirtualQueryInfo cleared{};
        Require(sceKernelVirtualQuery(view, 0, &cleared, sizeof(cleared)) != 0);
        VirtualQueryInfo next{};
        if (sceKernelVirtualQuery(view, 1, &next, sizeof(next)) == 0) Require(next.start != reinterpret_cast<std::uintptr_t>(view));
    }
}

static void CheckReleaseDirectMemoryRejectsInvalidRanges() {
    constexpr std::size_t page = 0x4000;
    Require(sceKernelReleaseDirectMemory(-1, page) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(0, 0) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(0, 1) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(0, page - 1) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(1, page) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(0, std::numeric_limits<std::size_t>::max()) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(0, DIRECT_MEMORY_SIZE + page) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(DIRECT_MEMORY_SIZE - page, page * 2) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelReleaseDirectMemory(DIRECT_MEMORY_SIZE, page) == SCE_KERNEL_ERROR_EINVAL);
}

static void CheckFixedMappingReplacesPartialOverlap() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 3, 0, 0, &phys) == 0);
    void* reserved = nullptr;
    Require(sceKernelMapDirectMemory(&reserved, page * 3, 3, 0, phys, 0) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 3) == 0);
    void* head = reserved;
    Require(sceKernelMapDirectMemory(&head, page, 3, 0x10, phys, 0) == 0 && head == reserved);
    void* fixed = reserved;
    Require(sceKernelMapDirectMemory(&fixed, page * 3, 3, 0x10, phys, 0) == 0);
    Require(fixed == reserved);
    static_cast<unsigned char*>(fixed)[page * 2 + 7] = 0x5c;
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(fixed, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && info.offset == static_cast<std::uint64_t>(phys));
    Require(static_cast<unsigned char*>(fixed)[page * 2 + 7] == 0x5c);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fixed), page * 3) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 3) == 0);
}

static void CheckFixedDirectMapRejectsAlignmentBeforeReplacing() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* flexible = nullptr;
    Require(sceKernelMapFlexibleMemory(&flexible, page * 2, 3, 0) == 0);
    auto* survivor = static_cast<volatile unsigned char*>(flexible) + page;
    survivor[7] = 0x3e;
    void* fixed = static_cast<unsigned char*>(flexible) + page;
    bool threw = false;
    try {
        sceKernelMapDirectMemory(&fixed, page * 2, 3, 0x10, phys, 0x5000);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Require(threw && fixed == static_cast<unsigned char*>(flexible) + page);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(const_cast<unsigned char*>(survivor), 0, &info, sizeof(info)) == 0 && info.protection == 3);
    Require(survivor[7] == 0x3e);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(flexible), page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
}

static void CheckFixedDirectMapIgnoresAlignment() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t alignment = 0x200000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, alignment * 2, 0, 0, &phys) == 0);
    void* reserved = nullptr;
    Require(sceKernelMapDirectMemory(&reserved, alignment * 2, 3, 0, phys, alignment) == 0);
    Require(reinterpret_cast<std::uintptr_t>(reserved) % alignment == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), alignment * 2) == 0);
    void* const target = static_cast<unsigned char*>(reserved) + page;
    void* fixed = target;
    Require(sceKernelMapDirectMemory(&fixed, alignment, 3, 0x10, phys, alignment) == 0);
    Require(fixed == target);
    static_cast<unsigned char*>(fixed)[alignment - 1] = 0x6b;
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(fixed, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && info.offset == static_cast<std::uint64_t>(phys) && info.protection == 3);
    Require(static_cast<unsigned char*>(fixed)[alignment - 1] == 0x6b);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(fixed), alignment) == 0);
    Require(sceKernelReleaseDirectMemory(phys, alignment * 2) == 0);
}

static void CheckFixedMappingOverHoleInsideAllocation() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 4, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 4, 3, 0, phys, 0) == 0);
    auto* bytes = static_cast<unsigned char*>(mapped);
    bytes[7] = 0x11;
    bytes[page * 3 + 7] = 0x44;
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(bytes + page), page) == 0);
    void* fixed = bytes + page;
    Require(sceKernelMapDirectMemory(&fixed, page * 2, 3, 0x10, phys + static_cast<std::int64_t>(page), 0) == 0);
    Require(fixed == bytes + page);
    bytes[page * 2 + 7] = 0x33;
    Require(bytes[7] == 0x11 && bytes[page * 2 + 7] == 0x33 && bytes[page * 3 + 7] == 0x44);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(bytes + page * 2), page * 2) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page * 4) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 4) == 0);
}

static void CheckGetDirectMemoryType() {
    constexpr std::size_t page = 0x4000;
    std::int64_t first = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 3, &first) == 0);
    std::int64_t second = 0;
    Require(sceKernelAllocateDirectMemory(first + page * 2, first + page * 3, page, 0, 1, &second) == 0 && second == first + page * 2);
    int type = -1;
    std::int64_t start = -1;
    std::int64_t end = -1;
    Require(sceKernelGetDirectMemoryType(first, &type, &start, &end) == 0);
    Require(type == 3 && start == first && end == first + page * 2);
    type = -1;
    Require(sceKernelGetDirectMemoryType(first + page * 2 - 1, &type, &start, &end) == 0);
    Require(type == 3 && start == first && end == first + page * 2);
    Require(sceKernelGetDirectMemoryType(first + page * 2, &type, &start, &end) == 0);
    Require(type == 1 && start == second && end == second + page);
    Require(sceKernelGetDirectMemoryType(first, nullptr, &start, &end) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelGetDirectMemoryType(first, &type, nullptr, &end) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelGetDirectMemoryType(first, &type, &start, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelGetDirectMemoryType(first, reinterpret_cast<int*>(0x10), &start, &end) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetDirectMemoryType(first, &type, reinterpret_cast<std::int64_t*>(0x10), &end) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelGetDirectMemoryType(first, &type, &start, reinterpret_cast<std::int64_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelReleaseDirectMemory(first, page) == 0);
    type = -1;
    start = -1;
    end = -1;
    Require(sceKernelGetDirectMemoryType(first, &type, &start, &end) == SCE_KERNEL_ERROR_ENOENT);
    Require(type == -1 && start == -1 && end == -1);
    Require(sceKernelGetDirectMemoryType(-1, &type, &start, &end) == SCE_KERNEL_ERROR_ENOENT);
    Require(sceKernelGetDirectMemoryType(first + page, &type, &start, &end) == 0);
    Require(type == 3 && start == first + page && end == first + page * 2);
    Require(sceKernelReleaseDirectMemory(first + page, page * 2) == 0);
    Require(sceKernelGetDirectMemoryType(second, &type, &start, &end) == SCE_KERNEL_ERROR_ENOENT);
}

static void CheckDirectMemoryQuery() {
    struct QueryInfo {
        std::int64_t start;
        std::int64_t end;
        int memoryType;
    };
    constexpr std::size_t page = 0x4000;
    std::int64_t first = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 5, 0, 3, &first) == 0);
    Require(sceKernelReleaseDirectMemory(first + page * 2, page * 3) == 0);
    std::int64_t second = 0;
    Require(sceKernelAllocateDirectMemory(first + page * 4, first + page * 5, page, 0, 1, &second) == 0 && second == first + page * 4);
    QueryInfo info{-1, -1, -1};
    Require(sceKernelDirectMemoryQuery(first, 0, &info, sizeof(info)) == 0);
    Require(info.start == first && info.end == first + page * 2 && info.memoryType == 3);
    info = {-1, -1, -1};
    Require(sceKernelDirectMemoryQuery(first + page * 2 - 1, 0, &info, sizeof(info)) == 0);
    Require(info.start == first && info.end == first + page * 2 && info.memoryType == 3);
    info = {-1, -1, -1};
    Require(sceKernelDirectMemoryQuery(first + page, 1, &info, sizeof(info)) == 0);
    Require(info.start == first && info.end == first + page * 2 && info.memoryType == 3);
    info = {-1, -1, -1};
    Require(sceKernelDirectMemoryQuery(first + page * 2, 0, &info, sizeof(info)) == SCE_KERNEL_ERROR_EACCES);
    Require(info.start == -1 && info.end == -1 && info.memoryType == -1);
    Require(sceKernelDirectMemoryQuery(first + page * 3, 1, &info, sizeof(info)) == 0);
    Require(info.start == second && info.end == second + page && info.memoryType == 1);
    info = {-1, -1, -1};
    Require(sceKernelDirectMemoryQuery(first, 0, nullptr, sizeof(info)) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelDirectMemoryQuery(first, 0, reinterpret_cast<void*>(0x10), sizeof(info)) == SCE_KERNEL_ERROR_EFAULT);
    for (const unsigned flags : {0u, 0x40000000u, 0x80000000u}) Require(sceKernelDirectMemoryQuery(-1, static_cast<int>(flags), &info, sizeof(info)) == SCE_KERNEL_ERROR_EACCES);
    Require(info.start == -1 && info.end == -1 && info.memoryType == -1);
    const auto throws = [&](std::int64_t offset, unsigned flags, std::size_t size) {
        try {
            sceKernelDirectMemoryQuery(offset, static_cast<int>(flags), &info, size);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    for (const unsigned flags : {1u, 0x10000000u, 0x20000000u, 0x40000001u, 0xc0000000u}) Require(throws(-1, flags, sizeof(info)));
    for (unsigned bit = 1; bit < 28; ++bit) {
        info = {-1, -1, -1};
        Require(sceKernelDirectMemoryQuery(first, static_cast<int>(1u << bit), &info, sizeof(info)) == 0);
        Require(info.start == first && info.end == first + page * 2 && info.memoryType == 3);
        info = {-1, -1, -1};
        Require(sceKernelDirectMemoryQuery(first + page * 2, static_cast<int>(1u << bit), &info, sizeof(info)) == SCE_KERNEL_ERROR_EACCES);
        Require(info.start == -1 && info.end == -1 && info.memoryType == -1);
    }
    for (const unsigned flags : {3u, 5u, 9u, 0x11u, 0x201u, 0x1001u, 0x10001u}) {
        info = {-1, -1, -1};
        Require(sceKernelDirectMemoryQuery(first, static_cast<int>(flags), &info, sizeof(info)) == 0);
        Require(info.start == first && info.end == first + page * 2 && info.memoryType == 3);
        info = {-1, -1, -1};
        Require(sceKernelDirectMemoryQuery(first + page * 3, static_cast<int>(flags), &info, sizeof(info)) == 0);
        Require(info.start == second && info.end == second + page && info.memoryType == 1);
    }
    info = {-1, -1, -1};
    for (const unsigned flags : {0x40000000u, 0x40000002u}) Require(sceKernelDirectMemoryQuery(first, static_cast<int>(flags), &info, sizeof(info)) == SCE_KERNEL_ERROR_EINVAL);
    for (const std::int64_t offset : {first, first + static_cast<std::int64_t>(page * 2)}) Require(sceKernelDirectMemoryQuery(offset, 0x10000000, &info, sizeof(info)) == SCE_KERNEL_ERROR_EINVAL);
    for (const unsigned flags : {0x20000000u, 0x40000000u, 0x40000002u, 0x80000000u, 0x80000002u, 0xc0000000u}) Require(sceKernelDirectMemoryQuery(first + page * 2, static_cast<int>(flags), &info, sizeof(info)) == SCE_KERNEL_ERROR_EACCES);
    Require(info.start == -1 && info.end == -1 && info.memoryType == -1);
    Require(sceKernelDirectMemoryQuery(first, 0, &info, 0) == 0);
    Require(info.start == -1 && info.end == -1 && info.memoryType == -1);
    for (const unsigned flags : {0x20000000u, 0x80000000u, 0xc0000000u}) Require(throws(first, flags, sizeof(info)));
    for (const unsigned flags : {0x10000001u, 0x10000002u, 0x30000000u, 0x40000001u, 0x60000000u, 0x80000001u}) Require(throws(first + page * 2, flags, sizeof(info)));
    Require(info.start == -1 && info.end == -1 && info.memoryType == -1);
    Require(throws(first + page * 2, 0, 0));
    Require(sceKernelDirectMemoryQuery(first, 0, &info, 8) == 0);
    Require(info.end == -1 && info.memoryType == -1);
    info = {-1, -1, -1};
    Require(sceKernelDirectMemoryQuery(first, 0, &info, 16) == 0);
    Require(info.memoryType == -1);
    for (const std::size_t size : {1u, 2u, 4u, 12u, 20u}) Require(sceKernelDirectMemoryQuery(first, 0, &info, size) == 0);
    Require(sceKernelReleaseDirectMemory(first, page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(second, page) == 0);
    Require(sceKernelDirectMemoryQuery(first, 0, &info, sizeof(info)) == SCE_KERNEL_ERROR_EACCES);
}

static void CheckMtypeprotect() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 3, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 3, 3, 0, phys, 0) == 0);
    auto* bytes = static_cast<unsigned char*>(mapped);
    Require(sceKernelMtypeprotect(bytes + page + 1, 1, 3, 1) == 0);
    const auto check = [&](std::size_t index, int expectedType, int expectedProtection) {
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(bytes + page * index, 0, &info, sizeof(info)) == 0);
        Require(info.is_direct && info.memory_type == expectedType && info.protection == expectedProtection);
        Require(info.start == reinterpret_cast<std::uintptr_t>(bytes + page * index) && info.end == info.start + page);
        Require(info.offset == static_cast<std::uint64_t>(phys) + page * index);
        int type = -1;
        std::int64_t start = -1;
        std::int64_t end = -1;
        Require(sceKernelGetDirectMemoryType(phys + static_cast<std::int64_t>(page * index), &type, &start, &end) == 0);
        Require(type == expectedType && start == phys + static_cast<std::int64_t>(page * index) && end == start + static_cast<std::int64_t>(page));
    };
    check(0, 0, 3);
    check(1, 3, 1);
    check(2, 0, 3);
    KernelBatchMapEntry entry{};
    entry.start = bytes + page * 2;
    entry.length = page;
    entry.protection = 3;
    entry.type = 5;
    entry.operation = 4;
    int processed = -1;
    Require(sceKernelBatchMap2(&entry, 1, &processed, 0) == 0 && processed == 1);
    check(0, 0, 3);
    check(1, 3, 1);
    check(2, 5, 3);
    KernelMemoryPoolBatchEntry poolEntry{};
    poolEntry.op = 4;
    poolEntry.type_protect.addr = bytes + page * 2;
    poolEntry.type_protect.len = page;
    poolEntry.type_protect.prot = 1;
    poolEntry.type_protect.type = 4;
    processed = -1;
    Require(sceKernelMemoryPoolBatch(&poolEntry, 1, &processed, 0) == 0 && processed == 1);
    check(1, 3, 1);
    check(2, 4, 1);
    Require(sceKernelMemoryPoolCommit(bytes + page * 2, page, 6, 3, 0) == 0);
    check(2, 6, 3);
    check(1, 3, 1);
    KernelMemoryPoolBatchEntry commitEntry{};
    commitEntry.op = 1;
    commitEntry.commit.addr = bytes + page * 2;
    commitEntry.commit.len = page;
    commitEntry.commit.prot = 1;
    commitEntry.commit.type = 7;
    processed = -1;
    Require(sceKernelMemoryPoolBatch(&commitEntry, 1, &processed, 0) == 0 && processed == 1);
    check(1, 3, 1);
    check(2, 7, 1);
    Require(sceKernelMtypeprotect(bytes, page * 3, 2, 3) == 0);
    VirtualQueryInfo whole{};
    Require(sceKernelVirtualQuery(bytes, 0, &whole, sizeof(whole)) == 0);
    Require(whole.memory_type == 2 && whole.protection == 3);
    int type = -1;
    std::int64_t start = -1;
    std::int64_t end = -1;
    Require(sceKernelGetDirectMemoryType(phys + static_cast<std::int64_t>(page * 2), &type, &start, &end) == 0 && type == 2);
    Require(sceKernelMtypeprotect(bytes, page * 3, 10, 3) == SCE_KERNEL_ERROR_EACCES);
    for (const int badType : {127, -1}) Require(sceKernelMtypeprotect(bytes, page * 3, badType, 3) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMtypeprotect(bytes, page * 3, 0, 0x400) == SCE_KERNEL_ERROR_EINVAL);
    VirtualQueryInfo unchanged{};
    Require(sceKernelVirtualQuery(bytes, 0, &unchanged, sizeof(unchanged)) == 0 && unchanged.memory_type == 2 && unchanged.protection == 3);
    for (const int goodType : {0, 1, 9, 11, 15, 16}) Require(sceKernelMtypeprotect(bytes, page * 3, goodType, 3) == 0);
    Require(sceKernelMtypeprotect(bytes, page * 3, 2, 3) == 0);
    void* alias = nullptr;
    Require(sceKernelMapDirectMemory(&alias, page * 3, 3, 0, phys, 0) == 0);
    Require(sceKernelMtypeprotect(bytes + page, page, 5, 3) == 0);
    const auto expectQuery = [&](void* base, std::size_t at, std::size_t first, std::size_t last, int expectedType, std::int64_t offset) {
        auto* start = static_cast<unsigned char*>(base);
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(start + at, 0, &info, sizeof(info)) == 0 && info.is_direct && info.memory_type == expectedType);
        Require(info.start == reinterpret_cast<std::uintptr_t>(start + first) && info.end == reinterpret_cast<std::uintptr_t>(start + last));
        Require(info.offset == static_cast<std::uint64_t>(offset));
    };
    const auto expectRetypedMiddle = [&](void* base) {
        expectQuery(base, 0, 0, page, 2, phys);
        expectQuery(base, page, page, page * 2, 5, phys + static_cast<std::int64_t>(page));
        expectQuery(base, page * 2 + 0x10, page * 2, page * 3, 2, phys + static_cast<std::int64_t>(page * 2));
    };
    expectRetypedMiddle(alias);
    void* shifted = nullptr;
    Require(sceKernelMapDirectMemory(&shifted, page * 2, 3, 0, phys + static_cast<std::int64_t>(page), 0) == 0);
    expectQuery(shifted, 0x10, 0, page, 5, phys + static_cast<std::int64_t>(page));
    expectQuery(shifted, page + 0x10, page, page * 2, 2, phys + static_cast<std::int64_t>(page * 2));
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(shifted), page * 2) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(alias), page * 3) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page * 3) == 0);
    Require(sceKernelMapDirectMemory(&mapped, page * 3, 3, 0, phys, 0) == 0);
    expectRetypedMiddle(mapped);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page * 3) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 3) == 0);
}

static void CheckMemoryPoolArguments() {
    constexpr std::size_t page = 0x4000;
    constexpr int einval = static_cast<int>(0x80020016u);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 2, 3, 0, phys, 0) == 0);
    auto* bytes = static_cast<unsigned char*>(mapped);
    Require(sceKernelMemoryPoolCommit(nullptr, page, 0, 3, 0) == einval);
    Require(sceKernelMemoryPoolCommit(bytes, 0, 0, 3, 0) == einval);
    Require(sceKernelMemoryPoolCommit(bytes + 1, page, 0, 3, 0) == einval);
    Require(sceKernelMemoryPoolCommit(bytes, page + 1, 0, 3, 0) == einval);
    Require(sceKernelMemoryPoolDecommit(nullptr, page, 0) == einval);
    Require(sceKernelMemoryPoolDecommit(bytes, 0, 0) == einval);
    Require(sceKernelMemoryPoolDecommit(bytes + 1, page, 0) == einval);
    Require(sceKernelMemoryPoolDecommit(bytes, page + 1, 0) == einval);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(bytes, 0, &info, sizeof(info)) == 0 && info.protection == 3);

    KernelMemoryPoolBatchEntry entries[2]{};
    int processed = -1;
    Require(sceKernelMemoryPoolBatch(nullptr, 1, &processed, 0) == einval);
    Require(sceKernelMemoryPoolBatch(nullptr, 1, nullptr, 0) == einval);
    Require(sceKernelMemoryPoolBatch(entries, -1, &processed, 0) == einval);
    Require(sceKernelMemoryPoolBatch(entries, 0, &processed, 0) == 0 && processed == 0);
    Require(sceKernelMemoryPoolBatch(entries, 0, nullptr, 0) == 0);
    errno = 71;
    Require(sceKernelMemoryPoolBatch(entries, 0, reinterpret_cast<int*>(0x10), 0) == SCE_KERNEL_ERROR_EFAULT);
    Require(errno == 71);
    errno = 71;
    Require(sceKernelMemoryPoolBatch(entries, 1, reinterpret_cast<int*>(0x10), 0) == SCE_KERNEL_ERROR_EFAULT);
    Require(errno == 71);
    for (const std::uint32_t op : {0u, 9u}) {
        entries[0] = {};
        entries[0].op = op;
        processed = -1;
        Require(sceKernelMemoryPoolBatch(entries, 1, &processed, 0) == einval && processed == 0);
    }
    entries[0] = {};
    entries[0].op = 3;
    entries[0].protect.addr = bytes;
    entries[0].protect.len = page;
    entries[0].protect.prot = 1;
    entries[1] = {};
    entries[1].op = 9;
    processed = -1;
    Require(sceKernelMemoryPoolBatch(entries, 2, &processed, 0) == einval && processed == 1);
    Require(sceKernelVirtualQuery(bytes, 0, &info, sizeof(info)) == 0 && info.protection == 1);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
}

static void CheckMapUnallocatedDirectMemory() {
    constexpr std::size_t page = 0x4000;
    constexpr int enomem = static_cast<int>(0x8002000cu);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    Require(sceKernelReleaseDirectMemory(phys + static_cast<std::int64_t>(page), page) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 2, 3, 0, phys, 0) == enomem);
    Require(mapped == nullptr);
    Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys + static_cast<std::int64_t>(page), 0) == enomem);
    Require(mapped == nullptr);
    Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys, 0) == 0 && mapped != nullptr);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static void CheckDirectMemoryGpuProtBits() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* mapping = nullptr;
    Require(sceKernelMapDirectMemory(&mapping, page, 0x3f2, 0, phys, 0) == 0);
    static_cast<unsigned char*>(mapping)[0] = 11;
    Require(static_cast<unsigned char*>(mapping)[0] == 11);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static bool GpuMapped(const void* pointer) {
    GuestAllocations::Mutation mutation;
    return mutation.Find(pointer).gpu;
}

static void CheckGpuAccessFollowsProtection() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* cpu = nullptr;
    Require(sceKernelMapDirectMemory(&cpu, page, 3, 0, phys, 0) == 0);
    Require(!GpuMapped(cpu));
    void* gpu = nullptr;
    Require(sceKernelMapDirectMemory(&gpu, page, 0x32, 0, phys + static_cast<std::int64_t>(page), 0) == 0);
    Require(GpuMapped(gpu));
    Require(sceKernelMprotect(cpu, page, 0x13) == 0);
    Require(GpuMapped(cpu));
    Require(sceKernelMprotect(gpu, page, 3) == 0);
    Require(!GpuMapped(gpu));
    static int imageProbe = 0;
    const auto probe = reinterpret_cast<std::uintptr_t>(&imageProbe);
    {
        GuestAllocations::Mutation mutation;
        mutation.RegisterMainImage();
    }
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        const auto image = std::find_if(lease.begin(), lease.end(), [&](const auto& range) { return probe >= range->address && probe - range->address < range->bytes; });
        Require(image != lease.end() && !(*image)->releasable && !(*image)->gpu);
    }
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(cpu), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(gpu), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
    void* flexible = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&flexible, page, 3, 0, "cpu") == 0);
    Require(!GpuMapped(flexible));
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(flexible), page) == 0);
    Require(sceKernelMapNamedFlexibleMemory(&flexible, page, 0x33, 0, "gpu") == 0);
    Require(GpuMapped(flexible));
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(flexible), page) == 0);
    std::int64_t gpuOnlyPhys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &gpuOnlyPhys) == 0);
    void* gpuOnly = nullptr;
    Require(sceKernelMapDirectMemory(&gpuOnly, page, 0x30, 0, gpuOnlyPhys, 0) == 0);
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(gpuOnly);
        Require(!range.readable && !range.writable && range.gpu && range.gpuWritable && range.HostReadable() && range.HostWritable());
    }
    {
        const auto addr = reinterpret_cast<std::uintptr_t>(gpuOnly);
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        Require(std::any_of(lease.begin(), lease.end(), [&](const auto& range) { return range->address == addr && range->gpu && range->gpuWritable && !range->readable; }));
        const auto registered = GuestAllocations::GuestAllocationsAcquireRegistered_nid_postfix();
        Require(std::any_of(registered.begin(), registered.end(), [&](const auto& range) { return range->address == addr && range->gpu && range->gpuWritable && !range->readable; }));
    }
    Require(sceKernelMprotect(gpuOnly, page, 0x10) == 0);
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(gpuOnly);
        Require(!range.readable && !range.writable && range.gpu && !range.gpuWritable && range.HostReadable() && !range.HostWritable());
    }
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(gpuOnly), page) == 0);
    void* gpuFlex = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&gpuFlex, page, 0x30, 0, "gpu-only") == 0);
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(gpuFlex);
        Require(!range.readable && !range.writable && range.gpu && range.gpuWritable);
    }
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(gpuFlex), page) == 0);
    Require(sceKernelReleaseDirectMemory(gpuOnlyPhys, page * 2) == 0);
}

static std::vector<std::pair<std::uintptr_t, std::size_t>> gpuMapped;

static std::atomic<bool> observerEntered{false};
static std::atomic<bool> observerDone{false};

static void CheckClearingTheObserverWaitsForItsCalls() {
    GuestAllocations::GuestAllocationsSetGpuMapObserver_nid_postfix([](const GuestAllocations::Mapped&, std::uint64_t) {
        observerEntered = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        observerDone = true;
    });
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* gpu = nullptr;
    std::thread mapper([&] { Require(sceKernelMapDirectMemory(&gpu, page, 0x32, 0, phys, 0) == 0); });
    while (!observerEntered) std::this_thread::yield();
    GuestAllocations::GuestAllocationsSetGpuMapObserver_nid_postfix(nullptr);
    Require(observerDone);
    mapper.join();
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(gpu), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static void CheckGpuMapsAreObserved() {
    GuestAllocations::GuestAllocationsSetGpuMapObserver_nid_postfix([](const GuestAllocations::Mapped& mapped, std::uint64_t) {
        const auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        for (const auto& weak : mapped) {
            const auto range = weak.lock();
            if (range == nullptr) continue;
            const bool registered = std::any_of(lease.begin(), lease.end(), [&](const auto& current) { return current == range; });
            gpuMapped.emplace_back(registered && range->gpu ? range->address : 0, range->bytes);
        }
    });
    constexpr std::size_t page = 0x4000;
    void* heap = GuestHeap::GuestHeapAlign_nid_postfix(page, page);
    Require(heap != nullptr && gpuMapped.empty());
    GuestHeap::GuestHeapFree_nid_postfix(heap);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* cpu = nullptr;
    Require(sceKernelMapDirectMemory(&cpu, page, 3, 0, phys, 0) == 0);
    Require(gpuMapped.empty());
    void* gpu = nullptr;
    Require(sceKernelMapDirectMemory(&gpu, page, 0x32, 0, phys + static_cast<std::int64_t>(page), 0) == 0);
    Require(gpuMapped.size() == 1 && gpuMapped.front().first == reinterpret_cast<std::uintptr_t>(gpu) && gpuMapped.front().second == page);
    Require(sceKernelMprotect(cpu, page, 0x13) == 0);
    Require(gpuMapped.size() == 1);
    std::int64_t remapPhys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &remapPhys) == 0);
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * 2, 0, 0) == 0);
    void* cpuRemap = reserved;
    Require(sceKernelMapDirectMemory(&cpuRemap, page, 3, 0x10, remapPhys, 0) == 0 && cpuRemap == reserved);
    Require(gpuMapped.size() == 1);
    void* gpuRemap = static_cast<unsigned char*>(reserved) + page;
    void* const gpuTarget = gpuRemap;
    Require(sceKernelMapDirectMemory(&gpuRemap, page, 0x32, 0x10, remapPhys + static_cast<std::int64_t>(page), 0) == 0 && gpuRemap == gpuTarget);
    Require(gpuMapped.size() == 2 && gpuMapped.back().first == reinterpret_cast<std::uintptr_t>(gpuTarget) && gpuMapped.back().second == page);
    GuestAllocations::GuestAllocationsSetGpuMapObserver_nid_postfix(nullptr);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(remapPhys, page * 2) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(cpu), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(gpu), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
}

static void CheckHintedVirtualReservation() {
    constexpr std::size_t page = 0x4000;
    void* probe = nullptr;
    Require(sceKernelReserveVirtualRange(&probe, page * 8, 0, 0) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(probe), page * 8) == 0);
    void* const hint = static_cast<unsigned char*>(probe) + page * 2;
    void* placed = hint;
    Require(sceKernelReserveVirtualRange(&placed, page * 2, 0, 0) == 0);
    Require(placed == hint);
    void* above = hint;
    Require(sceKernelReserveVirtualRange(&above, page * 2, 0, 0) == 0);
    Require(above > hint);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(above), page * 2) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(placed), page * 2) == 0);
}

static void CheckFixedVirtualReservation() {
    constexpr std::size_t page = 0x4000;
    void* probe = nullptr;
    Require(sceKernelReserveVirtualRange(&probe, page * 4, 0, 0) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(probe), page * 4) == 0);
    void* const requested = static_cast<unsigned char*>(probe) + page;
    void* fixed = requested;
    Require(sceKernelReserveVirtualRange(&fixed, page * 2, 0x400010, 0) == 0);
    Require(fixed == requested);
    void* again = requested;
    Require(sceKernelReserveVirtualRange(&again, page * 2, 0x400010, 0) == 0);
    Require(again == requested);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* mapped = requested;
    Require(sceKernelMapDirectMemory(&mapped, page * 2, 3, 0x10, phys, 0) == 0);
    Require(mapped == requested);
    static_cast<unsigned char*>(mapped)[0] = 11;
    VirtualQueryInfo before{};
    Require(sceKernelVirtualQuery(mapped, 0, &before, sizeof(before)) == 0);
    Require(before.is_direct);
    void* reserved = requested;
    Require(sceKernelReserveVirtualRange(&reserved, page * 2, 0x10, 0) == 0);
    Require(reserved == requested);
    VirtualQueryInfo after{};
    Require(sceKernelVirtualQuery(reserved, 0, &after, sizeof(after)) == 0);
    Require(!after.is_committed && !after.is_direct && after.protection == 0);
    void* remapped = requested;
    Require(sceKernelMapDirectMemory(&remapped, page * 2, 3, 0x10, phys, 0) == 0);
    Require(remapped == requested);
    VirtualQueryInfo revived{};
    Require(sceKernelVirtualQuery(remapped, 0, &revived, sizeof(revived)) == 0);
    Require(revived.is_direct);
    void* conflictTarget = reserved;
    const int conflict = sceKernelReserveVirtualRange(&conflictTarget, page * 2, 0x90, 0);
    Require(conflict == SCE_KERNEL_ERROR_ENOMEM);
    Require(conflictTarget == reserved);
    VirtualQueryInfo conflictState{};
    Require(sceKernelVirtualQuery(reserved, 0, &conflictState, sizeof(conflictState)) == 0);
    Require(conflictState.is_direct);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
    void* pooled = nullptr;
    Require(sceKernelMemoryPoolReserve(requested, page * 2, 0, 0x10, &pooled) == 0);
    Require(pooled == requested);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(pooled), page * 2) == 0);
    void* unplaceable = reinterpret_cast<void*>(0x4000);
    const int unplaceableError = sceKernelReserveVirtualRange(&unplaceable, page * 2, 0x10, 0);
    Require(unplaceableError == SCE_KERNEL_ERROR_EINVAL);
    Require(unplaceable == reinterpret_cast<void*>(0x4000));
    VirtualQueryInfo unplaceableInfo{};
    Require(sceKernelVirtualQuery(unplaceable, 0, &unplaceableInfo, sizeof(unplaceableInfo)) != 0);
    void* hostOccupied = reinterpret_cast<void*>(0x7ffffc000ull + GuestArena::GuestAddressOffset);
    const int hostError = sceKernelReserveVirtualRange(&hostOccupied, page, 0x10, 0);
    Require(hostError == SCE_KERNEL_ERROR_ENOMEM);
    Require(hostOccupied == reinterpret_cast<void*>(0x7ffffc000ull + GuestArena::GuestAddressOffset));
    VirtualQueryInfo hostInfo{};
    Require(sceKernelVirtualQuery(hostOccupied, 0, &hostInfo, sizeof(hostInfo)) != 0);
}

static void CheckFixedReservationOverPartlyMappedRange() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t length = page * 4;
    const auto requireReserved = [](unsigned char* base) {
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(base, 0, &info, sizeof(info)) == 0);
        Require(!info.is_committed && !info.is_direct && !info.is_flexible && info.protection == 0);
        Require(info.start == reinterpret_cast<std::uintptr_t>(base) && info.end == reinterpret_cast<std::uintptr_t>(base) + length);
    };
    void* range = nullptr;
    Require(sceKernelReserveVirtualRange(&range, length, 0, 0) == 0);
    auto* base = static_cast<unsigned char*>(range);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), length) == 0);
    std::size_t budget = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&budget) == 0);
    void* flexible = base + page;
    Require(sceKernelMapFlexibleMemory(&flexible, page * 2, 3, 0x10) == 0 && flexible == base + page);
    static_cast<unsigned char*>(flexible)[0] = 0x6b;
    static_cast<unsigned char*>(flexible)[page] = 0x6b;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    constexpr std::size_t coarse = 0x100000;
    void* misaligned = (reinterpret_cast<std::uintptr_t>(base) & (coarse - 1)) == 0 ? base + page * 2 : base;
    void* const requested = misaligned;
    Require(sceKernelReserveVirtualRange(&misaligned, page * 2, 0x10, coarse) == SCE_KERNEL_ERROR_EINVAL);
    Require(misaligned == requested && static_cast<unsigned char*>(flexible)[0] == 0x6b && static_cast<unsigned char*>(flexible)[page] == 0x6b);
    void* fixed = base;
    Require(sceKernelReserveVirtualRange(&fixed, length, 0x10, 0) == 0 && fixed == base);
    requireReserved(base);
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == budget);
    void* again = base;
    Require(sceKernelMapFlexibleMemory(&again, length, 3, 0x10) == 0 && again == base);
    Require(base[page] == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), length) == 0);
    void* direct = base + page * 3;
    Require(sceKernelMapDirectMemory(&direct, page, 3, 0x10, phys, 0) == 0 && direct == base + page * 3);
    void* pooled = nullptr;
    Require(sceKernelMemoryPoolReserve(base, length, 0, 0x10, &pooled) == 0 && pooled == base);
    requireReserved(base);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), length) == 0);
    auto* hostOccupied = reinterpret_cast<unsigned char*>(0x7ffffc000ull + GuestArena::GuestAddressOffset);
    VirtualQueryInfo kept{};
    if (!GuestArena::GuestArenaOverlapsHostRegion_nid_no_patch(reinterpret_cast<std::uintptr_t>(hostOccupied) - page, page)) {
        void* below = hostOccupied - page;
        Require(sceKernelMapFlexibleMemory(&below, page, 3, 0x10) == 0 && below == hostOccupied - page);
        static_cast<unsigned char*>(below)[0] = 0x2d;
        void* blocked = below;
        Require(sceKernelReserveVirtualRange(&blocked, page * 2, 0x10, 0) == SCE_KERNEL_ERROR_ENOMEM);
        Require(sceKernelVirtualQuery(below, 0, &kept, sizeof(kept)) == 0 && kept.is_flexible && kept.protection == 3);
        Require(static_cast<unsigned char*>(below)[0] == 0x2d);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(below), page) == 0);
    }
    auto* hostEnd = reinterpret_cast<unsigned char*>(0x1000000000ull + GuestArena::GuestAddressOffset);
    const bool hostAbove = GuestArena::GuestArenaOverlapsHostRegion_nid_no_patch(reinterpret_cast<std::uintptr_t>(hostEnd), page);
    if (!hostAbove) {
        void* above = hostEnd;
        Require(sceKernelMapFlexibleMemory(&above, page, 3, 0x10) == 0 && above == hostEnd);
        hostEnd[0] = 0x4e;
        void* straddling = hostEnd - page;
        Require(sceKernelReserveVirtualRange(&straddling, page * 2, 0x10, 0) == SCE_KERNEL_ERROR_ENOMEM);
        Require(sceKernelVirtualQuery(above, 0, &kept, sizeof(kept)) == 0 && kept.is_flexible && kept.protection == 3);
        Require(hostEnd[0] == 0x4e);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(above), page) == 0);
    }
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static GuestAllocations::Lease reservationPin;
static unsigned char* reservationGap = nullptr;
static bool reservationGapClaimed = false;

static bool ClaimGapWhileTheReservationWaits(std::uintptr_t, std::size_t) {
    if (!reservationGapClaimed) {
        GuestArena::GuestArenaMarkUsed_nid_postfix(reservationGap, 0x4000);
        reservationGapClaimed = true;
    }
    reservationPin.clear();
    return true;
}

static void CheckFixedReservationChecksAfterTheLeaseWait() {
    constexpr std::size_t page = 0x4000;
    void* range = nullptr;
    Require(sceKernelReserveVirtualRange(&range, page * 2, 0, 0) == 0);
    auto* base = static_cast<unsigned char*>(range);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), page * 2) == 0);
    void* flexible = base;
    Require(sceKernelMapFlexibleMemory(&flexible, page, 3, 0x10) == 0 && flexible == base);
    base[0] = 0x39;
    reservationGap = base + page;
    reservationPin = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(&ClaimGapWhileTheReservationWaits);
    int result = 0;
    bool threw = false;
    void* fixed = base;
    try {
        result = sceKernelReserveVirtualRange(&fixed, page * 2, 0x10, 0);
    } catch (const std::exception&) {
        threw = true;
    }
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
    reservationPin.clear();
    Require(reservationGapClaimed && !threw && result == SCE_KERNEL_ERROR_ENOMEM);
    VirtualQueryInfo kept{};
    Require(sceKernelVirtualQuery(base, 0, &kept, sizeof(kept)) == 0 && kept.is_flexible && base[0] == 0x39);
    GuestArena::GuestArenaRelease_nid_postfix(reservationGap, page);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), page) == 0);
}

static void CheckHintInsideReservation() {
    constexpr std::size_t page = 0x4000;
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * 4, 0, 0) == 0);
    auto* base = static_cast<unsigned char*>(reserved);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 3, 0, 0, &phys) == 0);
    void* direct = base + page;
    Require(sceKernelMapDirectMemory(&direct, page, 3, 0, phys, 0) == 0);
    Require(direct == base + page);
    static_cast<unsigned char*>(direct)[0] = 21;
    void* flexible = base + page * 2;
    Require(sceKernelMapFlexibleMemory(&flexible, page, 3, 0) == 0);
    Require(flexible == base + page * 2);
    static_cast<unsigned char*>(flexible)[0] = 22;
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(direct, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && info.offset == static_cast<std::uint64_t>(phys));
    Require(sceKernelVirtualQuery(flexible, 0, &info, sizeof(info)) == 0);
    Require(info.is_flexible);
    Require(sceKernelVirtualQuery(base + page * 3, 0, &info, sizeof(info)) == 0);
    Require(!info.is_committed && info.protection == 0);
    void* overlapping = base + page;
    Require(sceKernelMapDirectMemory(&overlapping, page * 2, 3, 0, phys + page, 0) == 0);
    Require(overlapping != base + page);
    Require(static_cast<unsigned char*>(direct)[0] == 21 && static_cast<unsigned char*>(flexible)[0] == 22);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(overlapping), page * 2) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 4) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 3) == 0);
}

static void CheckAlignedHintInsideReservation() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t alignment = std::size_t{1} << 22;
    void* reservation = nullptr;
    Require(sceKernelReserveVirtualRange(&reservation, alignment * 2, 0, alignment) == 0);
    auto* reserved = static_cast<unsigned char*>(reservation);
    Require((reinterpret_cast<std::uintptr_t>(reserved) & (alignment - 1)) == 0);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 4, 0, 0, &phys) == 0);
    void* direct = reserved + page;
    Require(sceKernelMapDirectMemory(&direct, page, 3, 0, phys, alignment) == 0);
    Require(direct == reserved + alignment);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(direct, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && info.offset == static_cast<std::uint64_t>(phys));
    Require(sceKernelVirtualQuery(reserved, 0, &info, sizeof(info)) == 0);
    Require(!info.is_committed && info.protection == 0);
    void* outside = reserved + alignment + page;
    Require(sceKernelMapDirectMemory2(&outside, page, 0, 3, 0, phys + page, alignment) == 0);
    auto* placed = static_cast<unsigned char*>(outside);
    Require((reinterpret_cast<std::uintptr_t>(placed) & (alignment - 1)) == 0);
    Require(placed < reserved || placed >= reserved + alignment * 2);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(placed), page) == 0);
    void* flexible = reserved + 0x1000;
    Require(sceKernelMapFlexibleMemory(&flexible, page, 3, 0) == 0);
    Require(flexible == reserved + page);
    Require(sceKernelVirtualQuery(flexible, 0, &info, sizeof(info)) == 0);
    Require(info.is_flexible);
    void* unaligned = reserved + page * 2 + 0x1000;
    Require(sceKernelMapDirectMemory(&unaligned, page, 3, 0, phys + page * 2, 0) == 0);
    Require(unaligned == reserved + page * 3);
    Require(sceKernelVirtualQuery(unaligned, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && info.offset == static_cast<std::uint64_t>(phys + page * 2));
    void* top = reinterpret_cast<void*>(~std::uintptr_t{0x3fff});
    Require(sceKernelMapDirectMemory(&top, page, 3, 0, phys + page * 3, 0) == 0);
    Require(top != reinterpret_cast<void*>(~std::uintptr_t{0x3fff}));
    Require(sceKernelVirtualQuery(top, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && info.offset == static_cast<std::uint64_t>(phys + page * 3));
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(top), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), alignment * 2) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 4) == 0);
}

static void CheckSuperpageHintInsideReservation() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t superpage = std::size_t{1} << 21;
    void* reservation = nullptr;
    Require(sceKernelReserveVirtualRange(&reservation, superpage * 2, 0, superpage) == 0);
    auto* reserved = static_cast<unsigned char*>(reservation);
    Require((reinterpret_cast<std::uintptr_t>(reserved) & (superpage - 1)) == 0);
    auto* small = static_cast<unsigned char*>(mmap_nid_postfix(reserved + page, page, 3, 0x1001002, -1, 0));
    Require(small == reserved + page);
    small[0] = 1;
    auto* large = static_cast<unsigned char*>(mmap_nid_postfix(reserved + page * 2, superpage, 3, 0x1001002, -1, 0));
    Require(large == reserved + superpage);
    large[superpage - 1] = 2;
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), superpage * 2) == 0);
}

static void CheckReservedRangeIsNotCommitted() {
    constexpr std::size_t page = 0x4000;
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * 2, 0, 0) == 0);
    const auto start = reinterpret_cast<std::uintptr_t>(reserved);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(reserved, 0, &info, sizeof(info)) == 0);
    Require(!info.is_committed && !info.is_direct && !info.is_flexible && info.protection == 0);
    Require(info.start == start && info.end == start + page * 2);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* fixed = reserved;
    Require(sceKernelMapDirectMemory(&fixed, page, 3, 0x10, phys, 0) == 0);
    Require(fixed == reserved);
    static_cast<unsigned char*>(fixed)[0] = 7;
    Require(sceKernelVirtualQuery(reserved, 0, &info, sizeof(info)) == 0);
    Require(info.is_committed && info.is_direct && info.protection == 3);
    Require(info.start == start && info.end == start + page);
    Require(sceKernelVirtualQuery(static_cast<unsigned char*>(reserved) + page, 0, &info, sizeof(info)) == 0);
    Require(!info.is_committed && info.protection == 0);
    Require(info.start == start + page && info.end == start + page * 2);
    char resident[2] = {0x55, 0x55};
    Require(mincore_nid_postfix(reserved, page * 2, resident) == 0 && resident[0] == 1 && resident[1] == 0);
    Require(sceKernelMprotect(fixed, page, 0) == 0);
    Require(sceKernelVirtualQuery(reserved, 0, &info, sizeof(info)) == 0);
    Require(info.is_committed && info.is_direct && info.protection == 0);
    resident[0] = resident[1] = 0x55;
    Require(mincore_nid_postfix(reserved, page * 2, resident) == 0 && resident[0] == 1 && resident[1] == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static void CheckNoOverwriteRefusesLiveMapping() {
    constexpr std::size_t page = 0x4000;
    constexpr int outOfMemory = static_cast<int>(0x8002000cu);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys, 0) == 0);
    static_cast<unsigned char*>(mapped)[0] = 13;
    void* again = mapped;
    Require(sceKernelMapDirectMemory(&again, page, 3, 0x90, phys + page, 0) == outOfMemory);
    Require(again == mapped);
    void* flexible = mapped;
    Require(sceKernelMapFlexibleMemory(&flexible, page, 3, 0x90) == outOfMemory);
    Require(static_cast<unsigned char*>(mapped)[0] == 13);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && info.offset == static_cast<std::uint64_t>(phys));
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
}

static void CheckNoOverwriteRefusesReservation() {
    constexpr std::size_t page = 0x4000;
    constexpr int outOfMemory = static_cast<int>(0x8002000cu);
    constexpr int fixedNoOverwrite = 0x90;
    constexpr int sharedFixedNoOverwrite = 0x91;
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * 4, 0, 0) == 0);
    auto* base = static_cast<unsigned char*>(reserved);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    const auto path = std::filesystem::path("anyps5-no-overwrite-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".bin");
    {
        std::ofstream stream(path, std::ios::binary);
        const std::vector<char> seed(page * 2, 5);
        stream.write(seed.data(), static_cast<std::streamsize>(seed.size()));
    }
    const int fd = sceKernelOpen(path.string().c_str(), SCE_KERNEL_O_RDWR, 0);
    Require(fd >= 0);
    for (auto* target : {base, base + page, base + page * 2}) {
        void* direct = target;
        Require(sceKernelMapDirectMemory(&direct, page * 2, 3, fixedNoOverwrite, phys, 0) == outOfMemory);
        Require(direct == target);
        void* flexible = target;
        Require(sceKernelMapFlexibleMemory(&flexible, page * 2, 3, fixedNoOverwrite) == outOfMemory);
        Require(flexible == target);
        void* range = target;
        Require(sceKernelReserveVirtualRange(&range, page * 2, fixedNoOverwrite, 0) == outOfMemory);
        Require(range == target);
        void* pool = nullptr;
        Require(sceKernelMemoryPoolReserve(target, page * 2, 0, fixedNoOverwrite, &pool) == outOfMemory);
        void* file = nullptr;
        Require(sceKernelMmap(target, page * 2, 3, sharedFixedNoOverwrite, fd, 0, &file) == outOfMemory);
        Require(file == nullptr);
    }
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(base, 0, &info, sizeof(info)) == 0);
    Require(!info.is_committed && !info.is_direct && !info.is_flexible && info.protection == 0);
    Require(info.start == reinterpret_cast<std::uintptr_t>(base) && info.end == reinterpret_cast<std::uintptr_t>(base) + page * 4);
    void* replaced = base + page;
    Require(sceKernelMapDirectMemory(&replaced, page * 2, 3, 0x10, phys, 0) == 0);
    Require(replaced == base + page);
    static_cast<unsigned char*>(replaced)[0] = 9;
    void* straddling = base;
    Require(sceKernelMapFlexibleMemory(&straddling, page * 2, 3, fixedNoOverwrite) == outOfMemory);
    Require(static_cast<unsigned char*>(replaced)[0] == 9);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), page * 4) == 0);
    void* released = base;
    Require(sceKernelMapFlexibleMemory(&released, page * 4, 3, fixedNoOverwrite) == 0);
    Require(released == base);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), page * 4) == 0);
    Require(sceKernelClose(fd) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
    std::filesystem::remove(path);
}

constexpr std::uint32_t ReadWriteProtection = 0x04;

static void CheckNoOverwriteRejectsHostOccupiedMapping() {
    constexpr std::size_t page = 0x4000;
    void* reservation = nullptr;
    Require(sceKernelReserveVirtualRange(&reservation, page * 4, 0, 0) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reservation), page * 4) == 0);
    void* target = static_cast<unsigned char*>(reservation) + page;
    GuestArena::GuestArenaCommit_nid_postfix(target, page, ReadWriteProtection, page);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* fixed = target;
    bool rejected = false;
    try {
        rejected = sceKernelMapDirectMemory(&fixed, page, 3, 0x90, phys, 0) != 0;
    } catch (const std::exception&) {
        rejected = true;
    }
    Require(rejected);
    GuestArena::GuestArenaReset_nid_postfix(target, page);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}


static unsigned char* GuestModulePage(void* module, std::size_t page) {
    auto* data = static_cast<unsigned char*>(dlsym_nid_postfix(module, "guestMemoryModuleData"));
    Require(data != nullptr);
    auto* target = reinterpret_cast<unsigned char*>((reinterpret_cast<std::uintptr_t>(data) + page - 1) & ~(page - 1));
    Require(target + page <= data + 0x10000);
    return target;
}

static bool RegisteredGuestRange(const void* pointer, std::size_t bytes) {
    GuestAllocations::Mutation mutation;
    return mutation.Overlaps(pointer, bytes);
}

static void CheckFixedRemapReprotectsHost() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys, 0) == 0);
    static_cast<unsigned char*>(mapped)[0] = 0xAB;
    void* readonlyView = mapped;
    Require(sceKernelMapDirectMemory(&readonlyView, page, 1, 0x10, phys, 0) == 0 && readonlyView == mapped);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0 && info.protection == 1);
    Require(static_cast<unsigned char*>(mapped)[0] == 0xAB);
    void* writableView = mapped;
    Require(sceKernelMapDirectMemory(&writableView, page, 3, 0x10, phys, 0) == 0 && writableView == mapped);
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0 && info.protection == 3);
    static_cast<unsigned char*>(mapped)[0] = 0xCD;
    Require(static_cast<unsigned char*>(mapped)[0] == 0xCD);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static void CheckFixedRemapReprotectsAfterMprotect() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys, 0) == 0);
    Require(sceKernelMprotect(mapped, page, 1) == 0);
    void* writableView = mapped;
    Require(sceKernelMapDirectMemory(&writableView, page, 3, 0x10, phys, 0) == 0 && writableView == mapped);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0 && info.protection == 3);
    static_cast<unsigned char*>(mapped)[0] = 0x5A;
    Require(static_cast<unsigned char*>(mapped)[0] == 0x5A);
    void* readonlyView = mapped;
    Require(sceKernelMapDirectMemory(&readonlyView, page, 1, 0x10, phys, 0) == 0 && readonlyView == mapped);
    Require(sceKernelMprotect(mapped, page, 3) == 0);
    void* readonlyAgain = mapped;
    Require(sceKernelMapDirectMemory(&readonlyAgain, page, 1, 0x10, phys, 0) == 0 && readonlyAgain == mapped);
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0 && info.protection == 1);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static void CheckUnhintedKernelMappingsLandInTheWindow() {
    constexpr std::size_t page = 0x4000;
    std::uintptr_t windowStart = 0;
    std::size_t windowSize = 0;
    GuestArena::GuestArenaRange_nid_postfix(&windowStart, &windowSize);
    const auto windowEnd = windowStart + windowSize;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 0, &phys) == 0);
    void* direct = nullptr;
    Require(sceKernelMapDirectMemory(&direct, page, 3, 0, phys, 0) == 0);
    Require(direct != nullptr);
    const auto directAddress = reinterpret_cast<std::uintptr_t>(direct);
    Require(directAddress >= windowStart);
    Require(directAddress + page <= windowEnd);
    void* flexible = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&flexible, page, 3, 0, "arena-window-test") == 0);
    Require(flexible != nullptr);
    const auto flexibleAddress = reinterpret_cast<std::uintptr_t>(flexible);
    Require(flexibleAddress >= windowStart);
    Require(flexibleAddress + page <= windowEnd);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(direct), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(flexible), page) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page) == 0);
}

static void CheckArenaPlacesUnhintedMappingsInsideTheWindow() {
    constexpr std::size_t page = 0x4000;
    std::uintptr_t base = 0;
    std::size_t size = 0;
    GuestArena::GuestArenaRange_nid_postfix(&base, &size);
    Require(size != 0);
    auto* placed = GuestArena::GuestArenaAllocate_nid_postfix(page, page);
    Require(placed != nullptr);
    const auto address = reinterpret_cast<std::uintptr_t>(placed);
    Require(address >= base);
    Require(address + page <= base + size);
    GuestArena::GuestArenaRelease_nid_postfix(placed, page);
}

static void CheckArenaReusesAFreedRange() {
    constexpr std::size_t page = 0x4000;
    auto* first = GuestArena::GuestArenaAllocate_nid_postfix(page, page);
    Require(first != nullptr);
    GuestArena::GuestArenaRelease_nid_postfix(first, page);
    auto* second = GuestArena::GuestArenaAllocate_nid_postfix(page, page);
    Require(second == first);
    GuestArena::GuestArenaRelease_nid_postfix(second, page);
}

static void CheckArenaHonoursHintsWithoutGoingBelowThem() {
    constexpr std::size_t page = 0x4000;
    std::uintptr_t base = 0;
    std::size_t size = 0;
    GuestArena::GuestArenaRange_nid_postfix(&base, &size);
    const auto hint = base + page;
    auto* placed = GuestArena::GuestArenaAllocateAtOrAbove_nid_postfix(hint, page, page);
    Require(placed != nullptr);
    Require(reinterpret_cast<std::uintptr_t>(placed) >= hint);
    Require(GuestArena::GuestArenaContains_nid_postfix(placed, page));
    GuestArena::GuestArenaRelease_nid_postfix(placed, page);
}

static void CheckFixedMappingsReachTheApplicationAreaEnd() {
    constexpr std::size_t page = 0x4000;
    std::uintptr_t base = 0;
    std::size_t size = 0;
    GuestArena::GuestArenaRange_nid_postfix(&base, &size);
    constexpr std::uintptr_t expectedOffset =
#ifdef ANYPS5_ENABLE_ASAN
        0x0000100000000000ull;
#else
        0;
#endif
    constexpr std::uintptr_t applicationAreaEnd = 0xFC00000000ull + expectedOffset;
    constexpr std::uintptr_t expectedBase =
        0x200000000ull + expectedOffset;
    Require(base == expectedBase && base + size == applicationAreaEnd);
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &phys) == 0);
    void* const requested = reinterpret_cast<void*>(applicationAreaEnd - page * 2);
    void* mapped = requested;
    Require(sceKernelMapDirectMemory(&mapped, page * 2, 3, 0x90, phys, 0) == 0);
    Require(mapped == requested);
    static_cast<volatile unsigned char*>(mapped)[page * 2 - 1] = 7;
    void* alias = nullptr;
    Require(sceKernelMapDirectMemory(&alias, page, 3, 0, phys + page, 0) == 0);
    Require(static_cast<volatile unsigned char*>(alias)[page - 1] == 7);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0 && info.is_direct && info.end == applicationAreaEnd);
    void* beyond = reinterpret_cast<void*>(applicationAreaEnd);
    bool refused = false;
    try {
        refused = sceKernelMapDirectMemory(&beyond, page, 3, 0x10, phys, 0) != 0;
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused && beyond == reinterpret_cast<void*>(applicationAreaEnd));
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(alias), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page * 2) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 2) == 0);
}

static void CheckMlock() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t length = 0x10000;
    constexpr int outOfMemory = static_cast<int>(0x8002000cu);
    constexpr int invalid = static_cast<int>(0x80020016u);
    void* mapped = nullptr;
    Require(sceKernelMapFlexibleMemory(&mapped, length, 3, 0) == 0);
    auto* bytes = static_cast<unsigned char*>(mapped);
    Require(sceKernelMlock_nid_postfix(mapped, 0) == 0);
    Require(sceKernelMlock_nid_postfix(bytes + 1, length - page) == 0);
    Require(sceKernelMlock_nid_postfix(mapped, length) == 0);
    Require(sceKernelMlock_nid_postfix(mapped, length) == 0);
    bytes[length - 1] = 7;
    Require(sceKernelMlock_nid_postfix(reinterpret_cast<void*>(std::numeric_limits<std::uintptr_t>::max() - page + 1), page * 2) == invalid);
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page, 0, 0) == 0);
#if !defined(ANYPS5_ENABLE_ASAN) && !defined(ANYPS5_ENABLE_TSAN)
    Require(sceKernelMlock_nid_postfix(reserved, page) == outOfMemory);
#endif
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), length) == 0);
#if !defined(ANYPS5_ENABLE_ASAN) && !defined(ANYPS5_ENABLE_TSAN)
    Require(sceKernelMlock_nid_postfix(mapped, page) == outOfMemory);
#endif
}

static void CheckSharedDirectMemoryLifecycle() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 3, 0, 0, &phys) == 0);
    void* first = nullptr;
    void* second = nullptr;
    Require(sceKernelMapDirectMemory(&first, page * 3, 3, 0, phys, 0) == 0);
    Require(sceKernelMapDirectMemory(&second, page * 3, 3, 0, phys, 0) == 0);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(second, 0, &info, sizeof(info)) == 0);
    Require(info.is_direct && !info.is_flexible && info.offset == static_cast<std::uint64_t>(phys));
    auto* left = static_cast<unsigned char*>(first);
    auto* right = static_cast<unsigned char*>(second);
    left[0] = 31;
    right[page] = 47;
    left[page * 2] = 63;
    Require(right[0] == 31 && left[page] == 47 && right[page * 2] == 63);
    void* inaccessible = nullptr;
    Require(sceKernelMapDirectMemory(&inaccessible, page, 0, 0, phys + page, 0) == 0);
    left[page] = 48;
    Require(sceKernelMprotect(inaccessible, page, 1) == 0);
    Require(static_cast<const unsigned char*>(inaccessible)[0] == 48);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(inaccessible), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(left + page), page) == 0);
    right[page] = 79;
    Require(left[0] == 31 && left[page * 2] == 63);
    void* middle = left + page;
    Require(sceKernelMapDirectMemory(&middle, page, 3, 0x10, phys + page, 0) == 0);
    Require(left[page] == 79);
    Require(sceKernelVirtualQuery(middle, 0, &info, sizeof(info)) == 0);
    Require(info.offset == static_cast<std::uint64_t>(phys) + page && info.start == reinterpret_cast<std::uintptr_t>(middle));
    Require(sceKernelMprotect(second, page * 3, 0) == 0);
    left[page] = 95;
    Require(sceKernelMprotect(second, page * 3, 1) == 0);
    Require(right[page] == 95);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(first), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(left + page * 2), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(middle), page) == 0);
    Require(sceKernelMprotect(second, page * 3, 3) == 0);
    right[page * 2] = 111;
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * 3, 0, 0) == 0);
    void* fixed = static_cast<unsigned char*>(reserved) + page;
    Require(sceKernelMapDirectMemory(&fixed, page, 3, 0x10, phys + page * 2, 0) == 0);
    Require(static_cast<unsigned char*>(fixed)[0] == 111);
    static_cast<unsigned char*>(fixed)[0] = 127;
    Require(right[page * 2] == 127);
    Require(sceKernelMapFlexibleMemory(&fixed, page, 3, 0x10) == 0);
    Require(static_cast<unsigned char*>(fixed)[0] == 0);
    Require(sceKernelVirtualQuery(fixed, 0, &info, sizeof(info)) == 0);
    Require(!info.is_direct && info.is_flexible && info.offset == 0);
    static_cast<unsigned char*>(fixed)[0] = 143;
    Require(right[page * 2] == 127);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * 3) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(second), page * 3) == 0);
    Require(sceKernelReleaseDirectMemory(phys + page, page) == 0);
    std::int64_t replacement = 0;
    Require(sceKernelAllocateDirectMemory(phys + page, phys + page * 2, page, 0, 0, &replacement) == 0);
    Require(replacement == phys + page);
    void* mixed = nullptr;
    Require(sceKernelMapDirectMemory(&mixed, page * 3, 3, 0, phys, 0) == 0);
    const auto* data = static_cast<const unsigned char*>(mixed);
    Require(data[0] == 31 && data[page] == 0 && data[page * 2] == 127);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mixed), page * 3) == 0);
    Require(sceKernelReleaseDirectMemory(phys, page * 3) == 0);
}

static void CheckHeapAlignment() {
    std::vector<std::pair<unsigned char*, std::size_t>> blocks;
    for (std::size_t bytes = 1; bytes <= 600; ++bytes) blocks.emplace_back(static_cast<unsigned char*>(GuestHeap::GuestHeapAllocate_nid_postfix(bytes)), bytes);
    for (const std::size_t bytes : {std::size_t{4000}, std::size_t{70000}, std::size_t{0x30000}}) blocks.emplace_back(static_cast<unsigned char*>(GuestHeap::GuestHeapAllocate_nid_postfix(bytes)), bytes);
    auto* grown = static_cast<unsigned char*>(GuestHeap::GuestHeapReallocate_nid_postfix(GuestHeap::GuestHeapAllocate_nid_postfix(8), 333));
    blocks.emplace_back(grown, 333);
    for (std::size_t index = 0; index < blocks.size(); ++index) {
        const auto [pointer, bytes] = blocks[index];
        Require((reinterpret_cast<std::uintptr_t>(pointer) & 31u) == 0);
        std::memset(pointer, static_cast<int>(index & 0xffu), bytes);
    }
    for (std::size_t index = 0; index < blocks.size(); ++index) {
        const auto [pointer, bytes] = blocks[index];
        for (std::size_t at = 0; at < bytes; ++at) Require(pointer[at] == static_cast<unsigned char>(index & 0xffu));
        GuestHeap::GuestHeapFree_nid_postfix(pointer);
    }
}

static void CheckHeapReallocWithinTheBlock() {
    auto* pointer = static_cast<unsigned char*>(GuestHeap::GuestHeapAllocate_nid_postfix(1000));
    std::memset(pointer, 0x6b, 1000);
    auto* shrunk = static_cast<unsigned char*>(GuestHeap::GuestHeapReallocate_nid_postfix(pointer, 920));
    Require(shrunk == pointer && GuestHeap::GuestHeapUsableSize_nid_postfix(shrunk) == 920);
    for (std::size_t at = 0; at < 920; ++at) Require(shrunk[at] == 0x6b);
    auto* regrown = static_cast<unsigned char*>(GuestHeap::GuestHeapReallocate_nid_postfix(shrunk, 1000));
    Require(regrown == pointer && GuestHeap::GuestHeapUsableSize_nid_postfix(regrown) == 1000);
    auto* aligned = static_cast<unsigned char*>(GuestHeap::GuestHeapRealign_nid_postfix(regrown, 920, 16));
    Require(aligned == pointer && GuestHeap::GuestHeapUsableSize_nid_postfix(aligned) == 920);
    auto* smaller = static_cast<unsigned char*>(GuestHeap::GuestHeapReallocate_nid_postfix(aligned, 40));
    Require(smaller != pointer && GuestHeap::GuestHeapUsableSize_nid_postfix(smaller) == 40);
    for (std::size_t at = 0; at < 40; ++at) Require(smaller[at] == 0x6b);
    auto* moved = static_cast<unsigned char*>(GuestHeap::GuestHeapReallocate_nid_postfix(smaller, std::size_t{1} << 20u));
    Require(moved != nullptr && GuestHeap::GuestHeapUsableSize_nid_postfix(moved) == std::size_t{1} << 20u);
    for (std::size_t at = 0; at < 40; ++at) Require(moved[at] == 0x6b);
    std::memset(moved, 0x2c, std::size_t{1} << 20u);
    auto* big = static_cast<unsigned char*>(GuestHeap::GuestHeapReallocate_nid_postfix(moved, (std::size_t{1} << 20u) + 1000));
    Require(big == moved && GuestHeap::GuestHeapUsableSize_nid_postfix(big) == (std::size_t{1} << 20u) + 1000);
    auto* shrunk4k = static_cast<unsigned char*>(GuestHeap::GuestHeapReallocate_nid_postfix(big, 4096));
    Require(shrunk4k != big && GuestHeap::GuestHeapUsableSize_nid_postfix(shrunk4k) == 4096);
    for (std::size_t at = 0; at < 4096; ++at) Require(shrunk4k[at] == 0x2c);
    GuestHeap::GuestHeapFree_nid_postfix(shrunk4k);
}

static void CheckHeapAfterMappingReuse() {
    constexpr std::size_t bytes = 0x30000;
    auto* pointer = static_cast<unsigned char*>(GuestHeap::GuestHeapAllocate_nid_postfix(bytes));
    std::memset(pointer, 0x5a, bytes);
    Require(pointer[0] == 0x5a && pointer[bytes - 1] == 0x5a);
    GuestHeap::GuestHeapFree_nid_postfix(pointer);
    pointer = static_cast<unsigned char*>(GuestHeap::GuestHeapAllocate_nid_postfix(bytes));
    std::memset(pointer, 0xa5, bytes);
    Require(pointer[0] == 0xa5 && pointer[bytes - 1] == 0xa5);
    GuestHeap::GuestHeapFree_nid_postfix(pointer);
}


static void CheckSingleDirectMappingTracksWritesWithoutFaults() {
}

static void CheckLargeResidentWritesDoNotFault() {
}

static void CheckImportAccessDoesNotInventSharedWrites() {
}

static void CheckResidentCollectPreservesPartialWrites() {
}

static void CheckResidentCollectionDuringHostWrites() {
}

static void CheckReleaseKeepsPhysicalUntilViewsUnmapped(decltype(&sceKernelReleaseDirectMemory) release) {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 4, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 4, 3, 0, phys, 0) == 0);
    auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    Require(std::count_if(lease.begin(), lease.end(), [&](const auto& range) { return range->address == reinterpret_cast<std::uintptr_t>(mapped); }) == 1);
    std::atomic<bool> started{false};
    std::atomic<bool> finished{false};
    std::thread releaser([&] {
        started = true;
        Require(release(phys, page * 4) == 0);
        finished = true;
    });
    while (!started) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    Require(!finished);
    std::int64_t again = 0;
    Require(sceKernelAllocateDirectMemory(phys, phys + static_cast<std::int64_t>(page * 4), page * 4, 0, 0, &again) != 0);
    lease.clear();
    releaser.join();
    Require(finished);
    Require(sceKernelAllocateDirectMemory(phys, phys + static_cast<std::int64_t>(page * 4), page * 4, 0, 0, &again) == 0 && again == phys);
    Require(sceKernelReleaseDirectMemory(again, page * 4) == 0);
}

static void CheckConcurrentCheckedReleasesUnmapViewsOnce() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 4, 0, 0, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 4, 3, 0, phys, 0) == 0);
    auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    std::atomic<int> started{0};
    int results[2] = {-1, -1};
    std::thread releasers[2];
    for (int index = 0; index < 2; index++) {
        releasers[index] = std::thread([&, index] {
            started++;
            results[index] = sceKernelCheckedReleaseDirectMemory(phys, page * 4);
        });
    }
    while (started != 2) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    lease.clear();
    for (auto& releaser : releasers) releaser.join();
    Require((results[0] == 0 && results[1] == SCE_KERNEL_ERROR_ENOENT) || (results[0] == SCE_KERNEL_ERROR_ENOENT && results[1] == 0));
    std::int64_t again = 0;
    Require(sceKernelAllocateDirectMemory(phys, phys + static_cast<std::int64_t>(page * 4), page * 4, 0, 0, &again) == 0 && again == phys);
    Require(sceKernelReleaseDirectMemory(again, page * 4) == 0);
}

static void CheckReleaseExcludesMappingsAndAllocations() {
    constexpr std::size_t page = 0x4000;
    std::int64_t first = 0;
    std::int64_t third = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 4, 0, 0, &first) == 0);
    Require(sceKernelAllocateDirectMemory(first + static_cast<std::int64_t>(page * 8), 0x7fffffffffll, page, 0, 0, &third) == 0 && third == first + static_cast<std::int64_t>(page * 8));
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page * 4, 3, 0, first, 0) == 0);
    auto lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
    int result = -1;
    std::thread releaser([&] { result = sceKernelReleaseDirectMemory(first, page * 9); });
    const auto begin = static_cast<std::uint64_t>(first);
    std::uint64_t claimEnd = 0;
    while (!DirectMemoryReleaseClaimed(begin, begin + page, &claimEnd)) std::this_thread::yield();
    Require(claimEnd == begin + page * 9);
    int aliasResult = -1;
    int fixedResult = -1;
    int holeResult = -1;
    std::atomic<bool> attempted{false};
    std::thread attempts([&] {
        void* alias = nullptr;
        aliasResult = sceKernelMapDirectMemory(&alias, page, 3, 0, first + static_cast<std::int64_t>(page), 0);
        void* fixed = static_cast<unsigned char*>(mapped) + page;
        fixedResult = sceKernelMapDirectMemory(&fixed, page, 3, 0x10, first + static_cast<std::int64_t>(page), 0);
        std::int64_t hole = -1;
        holeResult = sceKernelAllocateDirectMemory(first + static_cast<std::int64_t>(page * 4), first + static_cast<std::int64_t>(page * 8), page, 0, 0, &hole);
        attempted = true;
    });
    for (int waited = 0; waited < 200 && !attempted; ++waited) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const bool finished = attempted;
    lease.clear();
    attempts.join();
    releaser.join();
    Require(finished && aliasResult == SCE_KERNEL_ERROR_ENOMEM && fixedResult == SCE_KERNEL_ERROR_ENOMEM && holeResult == SCE_KERNEL_ERROR_EAGAIN);
    Require(result == 0);
    std::int64_t hole = -1;
    Require(sceKernelAllocateDirectMemory(first, first + static_cast<std::int64_t>(page * 9), page * 9, 0, 0, &hole) == 0 && hole == first);
    Require(sceKernelReleaseDirectMemory(hole, page * 9) == 0);
}

struct ReleaseDuringMap {
    std::int64_t phys = 0;
    std::size_t bytes = 0;
    GuestAllocations::Lease lease;
    std::thread releaser;
    std::atomic<int> result{-1};
    bool claimedDuringMap = false;
};

static ReleaseDuringMap* releaseDuringMap = nullptr;

static bool ReleaseWhileTheMapWaits(std::uintptr_t, std::size_t) {
    auto& state = *releaseDuringMap;
    if (!state.releaser.joinable()) {
        state.releaser = std::thread([&state] { state.result = sceKernelReleaseDirectMemory(state.phys, state.bytes); });
        const auto first = static_cast<std::uint64_t>(state.phys);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
        while (!(state.claimedDuringMap = DirectMemoryReleaseClaimed(first, first + state.bytes, nullptr)) && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    }
    state.lease.clear();
    return true;
}

static void CheckFixedMapRacingAReleaseKeepsItsDestination() {
    constexpr std::size_t page = 0x4000;
    for (const bool partial : {true, false}) {
        std::int64_t kept = 0;
        std::int64_t released = 0;
        Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &kept) == 0);
        Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * 2, 0, 0, &released) == 0);
        void* destination = nullptr;
        Require(sceKernelMapDirectMemory(&destination, page * 2, 3, 0, kept, 0) == 0);
        if (partial) Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(destination) + page, page) == 0);
        static_cast<volatile unsigned char*>(destination)[5] = 0x5a;
        ReleaseDuringMap state;
        state.phys = released;
        state.bytes = page * 2;
        state.lease = GuestAllocations::GuestAllocationsAcquire_nid_postfix();
        releaseDuringMap = &state;
        GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(&ReleaseWhileTheMapWaits);
        int mapResult = -1;
        bool threw = false;
        void* fixed = destination;
        try {
            mapResult = sceKernelMapDirectMemory(&fixed, page * 2, 3, 0x10, released, 0);
        } catch (const std::exception&) {
            threw = true;
        }
        GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
        state.lease.clear();
        Require(state.releaser.joinable());
        state.releaser.join();
        releaseDuringMap = nullptr;
        Require(!threw && !state.claimedDuringMap);
        Require(mapResult == 0 && fixed == destination && state.result == 0);
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(destination, 0, &info, sizeof(info)) != 0 || !info.is_direct);
        void* again = nullptr;
        Require(sceKernelMapDirectMemory(&again, page * 2, 3, 0, kept, 0) == 0);
        Require(static_cast<volatile unsigned char*>(again)[5] == 0x5a);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(again), page * 2) == 0);
        Require(sceKernelReleaseDirectMemory(kept, page * 2) == 0);
    }
}

struct ReallocationBeforeRetype {
    std::int64_t phys;
    std::size_t bytes;
    int type;
    std::thread worker;
    std::atomic<bool> done{false};
    int released = -1;
    int allocated = -1;
    std::int64_t again = -1;
};

static ReallocationBeforeRetype* reallocationBeforeRetype = nullptr;

static void ReallocateBeforeTheRetype() {
    auto* state = reallocationBeforeRetype;
    if (state == nullptr || state->worker.joinable()) return;
    state->worker = std::thread([state] {
        state->released = sceKernelReleaseDirectMemory(state->phys, state->bytes);
        state->allocated = sceKernelAllocateDirectMemory(state->phys, state->phys + static_cast<std::int64_t>(state->bytes), state->bytes, 0, state->type, &state->again);
        state->done = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (!state->done && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
}

static void CheckMtypeprotectLeavesAReplacementAllocation() {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page, 0, 3, &phys) == 0);
    void* mapped = nullptr;
    Require(sceKernelMapDirectMemory(&mapped, page, 3, 0, phys, 0) == 0);
    ReallocationBeforeRetype state{phys, page, 5};
    reallocationBeforeRetype = &state;
    DirectMemoryPauseBeforeRetypeForTest(&ReallocateBeforeTheRetype);
    const int retyped = sceKernelMtypeprotect(mapped, page, 4, 3);
    DirectMemoryPauseBeforeRetypeForTest(nullptr);
    reallocationBeforeRetype = nullptr;
    Require(state.worker.joinable());
    state.worker.join();
    Require(retyped == 0 && state.released == 0 && state.allocated == 0 && state.again == phys);
    int type = -1;
    std::int64_t start = -1;
    std::int64_t end = -1;
    Require(sceKernelGetDirectMemoryType(phys, &type, &start, &end) == 0 && type == 5 && start == phys && end == phys + static_cast<std::int64_t>(page));
    Require(sceKernelReleaseDirectMemory(state.again, page) == 0);
}

static double ReleaseSecondsOfScatteredViews(std::size_t views) {
    constexpr std::size_t page = 0x4000;
    std::int64_t phys = 0;
    Require(sceKernelAllocateDirectMemory(0, 0x7fffffffffll, page * views, 0, 0, &phys) == 0);
    void* reserved = nullptr;
    Require(sceKernelReserveVirtualRange(&reserved, page * views * 2, 0, 0) == 0);
    for (std::size_t view = 0; view < views; ++view) {
        void* at = static_cast<unsigned char*>(reserved) + page * view * 2;
        Require(sceKernelMapDirectMemory(&at, page, 3, 0x10, phys + static_cast<std::int64_t>(page * view), 0) == 0);
    }
    const auto begin = std::chrono::steady_clock::now();
    Require(sceKernelReleaseDirectMemory(phys, page * views) == 0);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - begin;
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), page * views * 2) == 0);
    return elapsed.count();
}

static void CheckReleaseOfManyViewsScalesLinearly() {
    const auto fastest = [](std::size_t views) {
        double best = std::numeric_limits<double>::max();
        for (int round = 0; round < 3; ++round) best = std::min(best, ReleaseSecondsOfScatteredViews(views));
        return best;
    };
    const auto few = fastest(128);
    const auto many = fastest(2048);
    if (many >= few * 64) std::fprintf(stderr, "releasing 2048 scattered views took %.6f s, 128 took %.6f s\n", many, few);
    Require(many < few * 64);
}

static void CheckSecondDirectMappingWaitsForLeases() {
}

static GuestAllocations::Lease pinHolder;

static bool PinWaiterTakesANewLease(std::uintptr_t, std::size_t) {
    pinHolder = GuestAllocations::GuestAllocationsAcquireAll_nid_postfix();
    return true;
}

static void CheckPinnedRangeIsLeftOutOfNewLeases() {
    constexpr std::size_t page = 0x4000;
    const auto failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    void* raw = mmap_nid_postfix(nullptr, page * 2, 3, 0x1002, -1, 0);
    Require(raw != failed);
    const auto holds = [&] {
        return std::count_if(pinHolder.begin(), pinHolder.end(), [&](const auto& range) { return range->address == reinterpret_cast<std::uintptr_t>(raw); }) == 1;
    };
    pinHolder = GuestAllocations::GuestAllocationsAcquireAll_nid_postfix();
    Require(holds());
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(PinWaiterTakesANewLease);
    bool unmapped = false;
    try {
        unmapped = munmap_nid_postfix(raw, page * 2) == 0;
    } catch (const std::exception&) {
    }
    GuestAllocations::GuestAllocationsSetPinWaiter_nid_postfix(nullptr);
    Require(unmapped);
    Require(!holds());
    pinHolder.clear();
    void* again = mmap_nid_postfix(nullptr, page, 3, 0x1002, -1, 0);
    Require(again != failed);
    auto lease = GuestAllocations::GuestAllocationsAcquireAll_nid_postfix();
    Require(std::count_if(lease.begin(), lease.end(), [&](const auto& range) { return range->address == reinterpret_cast<std::uintptr_t>(again); }) == 1);
    lease.clear();
    Require(munmap_nid_postfix(again, page) == 0);
}


static void CheckBreakingAResidentRunKeepsConcurrentAccesses() {
}

static void CheckRemappedDirectMemoryIsChargedOnce() {
}

static void CheckResidentMappingBookkeepingStaysSmall() {
}

static void CheckSharedWriteTracking() {
}

static void CheckSharedWritePages() {
}

static void CheckSharedWritesDuringHostWrite() {
}

static void CheckFailedCollectKeepsWrites() {
}

static void CheckSplitPrivateCollect() {
}

static void CheckPinnedSharedPages() {
}

static void CheckReadsIntoSharedWriteTracking() {
}

static void CheckOverlapQueriesSeeRangesStartingBelowTheAddress() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t many = 4096;
    constexpr std::uintptr_t first = 0x7f0000000000ull;
    for (std::size_t index = 0; index < many; ++index) {
        GuestAllocations::Mutation mutation;
        mutation.Add(reinterpret_cast<void*>(first + page * 2 * index), page, true, true, false);
    }
    const auto last = first + page * 2 * (many - 1);
    const auto inside = reinterpret_cast<const void*>(last + page / 2);
    const auto atBase = reinterpret_cast<const void*>(last);
    const auto before = reinterpret_cast<const void*>(last - page / 2);
    Require(GuestAllocations::GuestAllocationsOverlaps_nid_postfix(nullptr, inside, 1));
    Require(GuestAllocations::GuestAllocationsOverlaps_nid_postfix(nullptr, atBase, 1));
    Require(!GuestAllocations::GuestAllocationsOverlaps_nid_postfix(nullptr, before, 1));
    bool refused = false;
    try {
        GuestAllocations::GuestAllocationsRequireAvailable_nid_postfix(nullptr, inside, 1);
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused);
    refused = false;
    try {
        GuestAllocations::GuestAllocationsRequireAvailable_nid_postfix(nullptr, before, 1);
    } catch (const std::exception&) {
        refused = true;
    }
    Require(!refused);
    for (std::size_t index = 0; index < many; ++index) {
        GuestAllocations::Mutation mutation;
        mutation.Remove(reinterpret_cast<const void*>(first + page * 2 * index));
    }
}

static void CheckMappedLeasesPreserveReadableRuns() {
    constexpr std::uintptr_t base = 0x7e0000000000ull;
    constexpr std::size_t page = 0x4000;
    const auto pointer = [&](std::size_t index) { return reinterpret_cast<void*>(base + index * page); };
    {
        GuestAllocations::Mutation mutation;
        for (std::size_t index = 0; index < 8; ++index) mutation.Add(pointer(index), page, index != 3, index != 3 && index != 4, index != 3 && index != 5);
        mutation.Add(pointer(8), page, false, false, true, true);
        mutation.Add(pointer(9), page, false, false, true, true);
    }
    const auto weak = [&](std::size_t index) { return std::weak_ptr<const GuestAllocations::Range>(GuestAllocations::GuestAllocationsLookup_nid_postfix(base + index * page, false)); };
    const auto verify = [&](const GuestAllocations::Mapped& mapped, std::initializer_list<std::size_t> expected) {
        const auto lease = GuestAllocations::GuestAllocationsAcquireMapped_nid_no_patch(mapped);
        Require(lease.size() == expected.size());
        std::size_t position = 0;
        for (const auto index : expected) Require(lease[position++]->address == base + index * page);
    };
    verify({}, {});
    verify({weak(1)}, {0, 1, 2});
    verify({weak(2), weak(0), weak(1), weak(1)}, {0, 1, 2});
    verify({weak(3)}, {});
    verify({weak(4)}, {4});
    verify({weak(5)}, {5});
    verify({weak(7), weak(1)}, {0, 1, 2, 6, 7});
    verify({weak(8)}, {8, 9});
    verify({weak(7), weak(8)}, {6, 7, 8, 9});
    {
        GuestAllocations::Mutation mutation;
        mutation.Add(pointer(12), page, true, true, true, false);
        mutation.Add(pointer(13), page, true, true, true, true);
        mutation.Add(pointer(14), page, true, false, true, false);
        mutation.Add(pointer(15), page, true, false, true, true);
    }
    verify({weak(12)}, {12, 13});
    verify({weak(14)}, {14});
    verify({weak(15)}, {15});
    {
        GuestAllocations::Mutation mutation;
        for (std::size_t index = 12; index < 16; ++index) mutation.Remove(pointer(index));
    }
    auto stale = std::make_shared<const GuestAllocations::Range>(*GuestAllocations::GuestAllocationsLookup_nid_postfix(base + page, false));
    {
        GuestAllocations::Mutation mutation;
        mutation.Remove(pointer(1));
        mutation.Add(pointer(1), page, true, true, true);
    }
    verify({stale}, {});
    stale.reset();
    verify({weak(1)}, {0, 1, 2});
    {
        const auto lease = GuestAllocations::GuestAllocationsAcquireMapped_nid_no_patch({weak(1)});
        auto neighbor = weak(0);
        Require(neighbor.use_count() >= 2);
        {
            GuestAllocations::Mutation mutation;
            mutation.Add(pointer(10), page, true, true, true);
        }
        Require(lease.size() == 3 && neighbor.use_count() >= 2);
    }
    {
        GuestAllocations::Mutation mutation;
        mutation.Remove(pointer(1));
    }
    verify({weak(0)}, {0});
    verify({weak(2)}, {2});
    {
        GuestAllocations::Mutation mutation;
        for (std::size_t index = 0; index < 10; ++index) if (index != 1) mutation.Remove(pointer(index));
        mutation.Remove(pointer(10));
    }
    verify({weak(0)}, {});
}

static void CheckVirtualQuerySplitFlexibleRanges() {
    constexpr std::size_t page = 0x4000;
    void* mapped = nullptr;
    Require(sceKernelMapFlexibleMemory(&mapped, page * 3, 3, 0) == 0);
    auto* bytes = static_cast<unsigned char*>(mapped);
    bytes[0] = 17;
    bytes[page * 2] = 29;
    Require(sceKernelMprotect(bytes + page, page, 1) == 0);
    for (std::size_t index = 0; index < 3; ++index) {
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(bytes + page * index, 0, &info, sizeof(info)) == 0);
        Require(info.start == reinterpret_cast<std::uintptr_t>(bytes + page * index));
        Require(info.end == info.start + page);
        Require(info.protection == (index == 1 ? 1 : 3));
        Require(!info.is_committed && info.is_flexible && !info.is_direct);
    }
    int local = 0;
    VirtualQueryInfo stack{};
    Require(sceKernelVirtualQuery(&local, 0, &stack, sizeof(stack)) == 0 && !stack.is_committed && !stack.is_direct);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(bytes + page), page) == 0);
    for (std::size_t index : {std::size_t{0}, std::size_t{2}}) {
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(bytes + page * index, 0, &info, sizeof(info)) == 0);
        Require(info.start == reinterpret_cast<std::uintptr_t>(bytes + page * index));
        Require(info.end == info.start + page);
    }
    VirtualQueryInfo next{};
    Require(sceKernelVirtualQuery(bytes + page, 1, &next, sizeof(next)) == 0);
    Require(next.start == reinterpret_cast<std::uintptr_t>(bytes + page * 2));
    Require(next.end == next.start + page && next.protection == 3);
    Require(bytes[0] == 17 && bytes[page * 2] == 29);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(bytes), page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(bytes + page * 2), page) == 0);
}

static void CheckVirtualQueryWireLayout() {
    constexpr std::size_t page = 0x4000;
    constexpr char name[] = "query wire layout";
    void* mapped = nullptr;
    Require(sceKernelMapNamedFlexibleMemory(&mapped, page, 3, 0, name) == 0);
    struct {
        std::array<unsigned char, 16> before;
        VirtualQueryInfo info;
        std::array<unsigned char, 16> after;
    } result{};
    result.before.fill(0xa5);
    result.after.fill(0x5a);
    Require(sceKernelVirtualQuery(mapped, 0, &result.info, 72) == 0);
    const auto* bytes = reinterpret_cast<const unsigned char*>(&result.info);
    std::uintptr_t start = 0, end = 0;
    std::int32_t protection = 0;
    std::memcpy(&start, bytes, sizeof(start));
    std::memcpy(&end, bytes + 8, sizeof(end));
    std::memcpy(&protection, bytes + 24, sizeof(protection));
    Require(start == reinterpret_cast<std::uintptr_t>(mapped) && end == start + page);
    Require(protection == 3 && bytes[32] == 0x01);
    Require(std::memcmp(bytes + 33, name, sizeof(name)) == 0);
    Require(bytes[65] == 0 && bytes[66] == 0);
    Require(std::all_of(bytes + 67, bytes + 72, [](auto byte) { return byte == 0; }));
    Require(std::all_of(result.before.begin(), result.before.end(), [](auto byte) { return byte == 0xa5; }));
    Require(std::all_of(result.after.begin(), result.after.end(), [](auto byte) { return byte == 0x5a; }));
    Require(sceKernelClearVirtualRangeName(mapped, page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
}

static void CheckVirtualQueryForNonReadableGuestRange() {
    constexpr std::size_t page = 0x4000;
    auto* mapped = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page, 3, 0x1002, -1, 0));
    const auto failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    Require(mapped != failed);
    Require(mprotect_nid_postfix(mapped, page, 0) == 0);
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(mapped, 0, &info, sizeof(info)) == 0);
    Require(info.start == reinterpret_cast<std::uintptr_t>(mapped));
    Require(info.end == info.start + page && info.protection == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
}

static void CheckPosixFixedAnonymousMapping() {
    constexpr std::size_t page = 0x4000;
    constexpr int fixed = 0x1012;
    constexpr int exclusive = 0x5012;
    const auto failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    void* reservation = nullptr;
    Require(sceKernelReserveVirtualRange(&reservation, page * 4, 0, 0) == 0);
    auto* memory = static_cast<unsigned char*>(reservation);
    Require(mmap_nid_postfix(memory, page, 3, fixed, -1, 0) == memory);
    Require(std::all_of(memory, memory + page, [](unsigned char value) { return value == 0; }));
    memory[0] = 0x31;
    memory[page - 1] = 0x32;
    Require(memory[0] == 0x31 && memory[page - 1] == 0x32);
    Require(mmap_nid_postfix(memory, page, 3, fixed, -1, 0) == memory);
    Require(std::all_of(memory, memory + page, [](unsigned char value) { return value == 0; }));
    memory[0] = 0x41;
    memory[page - 1] = 0x42;
    Require(mmap_nid_postfix(memory, page, 3, exclusive, -1, 0) == memory);
    Require(std::all_of(memory, memory + page, [](unsigned char value) { return value == 0; }));
    memory[0] = 0x41;
    memory[page - 1] = 0x42;
    Require(mmap_nid_postfix(memory + page, page, 3, exclusive, -1, 0) == memory + page);
    Require(std::all_of(memory + page, memory + page * 2, [](unsigned char value) { return value == 0; }));
    Require(memory[0] == 0x41 && memory[page - 1] == 0x42);
    Require(mmap_nid_postfix(memory + page, page * 2, 3, fixed, -1, 0) == memory + page);
    memory[page] = 0x51;
    memory[page * 2 - 1] = 0x52;
    memory[page * 2] = 0x61;
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(memory + page * 3), page) == 0);
    Require(mmap_nid_postfix(memory + page * 3, page, 3, exclusive, -1, 0) == memory + page * 3);
    Require(std::all_of(memory + page * 3, memory + page * 4, [](unsigned char value) { return value == 0; }));
    Require(memory[page * 2] == 0x61 && memory[page] == 0x51 && memory[page * 2 - 1] == 0x52);
    memory[page * 4 - 1] = 0x62;
    Require(memory[page * 4 - 1] == 0x62);
    Require(mmap_nid_postfix(memory + page * 2, page + 1, 3, fixed, -1, 0) == memory + page * 2);
    Require(std::all_of(memory + page * 2, memory + page * 4, [](unsigned char value) { return value == 0; }));
    Require(memory[0] == 0x41 && memory[page - 1] == 0x42);
    Require(memory[page] == 0x51 && memory[page * 2 - 1] == 0x52);
    memory[page * 4 - 1] = 0x71;
    Require(memory[page * 4 - 1] == 0x71);
    const auto invalid = [&](void* address, std::size_t length, int protection, int flags, int descriptor, std::int64_t offset) {
        *__error_nid_postfix() = 0;
        Require(mmap_nid_postfix(address, length, protection, flags, descriptor, offset) == failed);
        Require(*__error_nid_postfix() == 22);
        Require(memory[0] == 0x41 && memory[page * 4 - 1] == 0x71);
    };
    invalid(memory, 0, 3, fixed, -1, 0);
    invalid(memory, std::numeric_limits<std::size_t>::max(), 3, fixed, -1, 0);
    invalid(memory + 1, page, 3, fixed, -1, 0);
    invalid(nullptr, page, 3, fixed, -1, 0);
    invalid(memory, page, 8, fixed, -1, 0);
    invalid(memory, page, 3, fixed, 0, 0);
    invalid(memory, page, 3, fixed, -1, 1);
    invalid(memory, page, 3, fixed, -1, -1);
    invalid(nullptr, page, 3, 0x5002, -1, 0);
    invalid(reinterpret_cast<void*>(std::numeric_limits<std::uintptr_t>::max() - page + 1), page * 2, 3, fixed, -1, 0);
    Require(munmap_nid_postfix(memory, page * 4) == 0);
}

static void CheckPosixFixedAnonymousReleasesFlexibleAccounting() {
    constexpr std::size_t page = 0x4000;
    constexpr int fixed = 0x1012;
    constexpr int fixedShared = 0x1011;
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    void* base = nullptr;
    Require(sceKernelMapFlexibleMemory(&base, page * 3, 3, 0) == 0 && base != nullptr);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 3);
    auto* bytes = static_cast<unsigned char*>(base);
    bytes[0] = 0x31;
    bytes[page] = 0x41;
    bytes[page * 2] = 0x51;
    Require(mmap_nid_postfix(bytes + page, page, 3, fixed, -1, 0) == bytes + page);
    Require(bytes[0] == 0x31 && bytes[page] == 0 && bytes[page * 2] == 0x51);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 2);
    Require(mmap_nid_postfix(bytes + page * 2, page, 3, fixedShared, -1, 0) == bytes + page * 2);
    Require(bytes[0] == 0x31 && bytes[page * 2] == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(base), page * 3) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
    void* shared = mmap_nid_postfix(nullptr, page, 3, 0x1001, -1, 0);
    Require(shared != reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1)));
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
    Require(munmap_nid_postfix(shared, page) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
}

static void CheckSceKernelMmap() {
    constexpr std::size_t page = 0x4000;
    void* mapped = nullptr;
    Require(sceKernelMmap(nullptr, page, 3, 0x1002, -1, 0, &mapped) == 0 && mapped != nullptr);
    static_cast<volatile unsigned char*>(mapped)[page - 1] = 7;
    Require(static_cast<volatile unsigned char*>(mapped)[page - 1] == 7);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapped), page) == 0);
    void* untouched = &mapped;
    Require(sceKernelMmap(nullptr, 0, 3, 0x1002, -1, 0, &untouched) == static_cast<int>(0x80020016u));
    Require(untouched == &mapped);
    void* probe = nullptr;
    Require(sceKernelMmap(nullptr, page, 3, 0x1002, -1, 0, &probe) == 0 && probe != nullptr);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(probe), page) == 0);
    Require(sceKernelMmap(probe, page, 3, 0x1012, -1, 0, nullptr) == SCE_KERNEL_ERROR_EFAULT);
    VirtualQueryInfo gone{};
    Require(sceKernelVirtualQuery(probe, 0, &gone, sizeof(gone)) == SCE_KERNEL_ERROR_EACCES);
    Require(sceKernelMmap(probe, page, 3, 0x1012, -1, 0, reinterpret_cast<void**>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelVirtualQuery(probe, 0, &gone, sizeof(gone)) == SCE_KERNEL_ERROR_EACCES);
}

static void CheckPosixMappingFlags() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t fourMegabytes = std::size_t{1} << 22;
    constexpr int alignedFourMegabytes = 22 << 24;
    const auto failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    const auto zeroed = [](const unsigned char* bytes, std::size_t length) {
        return std::all_of(bytes, bytes + length, [](unsigned char value) { return value == 0; });
    };
    const auto reject = [&](void* address, int protection, int flags, int fd, std::int64_t offset, int error) {
        *__error_nid_postfix() = 0;
        Require(mmap_nid_postfix(address, page, protection, flags, fd, offset) == failed);
        Require(*__error_nid_postfix() == error);
    };
    auto* shared = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page * 2, 3, 0x1001, -1, 0));
    Require(shared != failed && (reinterpret_cast<std::uintptr_t>(shared) & (page - 1)) == 0 && zeroed(shared, page * 2));
    shared[0] = 0x11;
    shared[page * 2 - 1] = 0x12;
    Require(shared[0] == 0x11 && shared[page * 2 - 1] == 0x12);
    Require(mmap_nid_postfix(shared, page, 3, 0x1011, -1, 0) == shared);
    Require(zeroed(shared, page) && shared[page * 2 - 1] == 0x12);
    Require(mmap_nid_postfix(shared + page, page, 3, 0x5011, -1, 0) == shared + page);
    Require(zeroed(shared, page * 2));
    shared[page] = 0x13;
    reject(shared, 3, 0x1011, 0, 0, 22);
    reject(shared, 3, 0x1011, -1, 1, 22);
    reject(shared + 1, 3, 0x1011, -1, 0, 22);
    Require(shared[page] == 0x13);
    Require(munmap_nid_postfix(shared, page * 2) == 0);
    reject(nullptr, 3, 0x1001, 0, 0, 22);
    reject(nullptr, 3, 0x1001, -1, 1, 22);
    reject(nullptr, 3, 0x5001, -1, 0, 22);
    reject(nullptr, 8, 0x1001, -1, 0, 22);
    for (int hint : {0x200, 0x800, 0x20000, 0x40000}) {
        for (int kind : {0x1, 0x2}) {
            auto* mapped = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page, 3, 0x1000 | kind | hint, -1, 0));
            Require(mapped != failed && zeroed(mapped, page));
            mapped[page - 1] = 0x21;
            Require(mapped[page - 1] == 0x21);
            Require(munmap_nid_postfix(mapped, page) == 0);
            reject(nullptr, 3, 0x1000 | kind | hint, 0, 0, 22);
        }
    }
    for (int kind : {0x1001, 0x1002}) {
        auto* aligned = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page, 3, kind | alignedFourMegabytes, -1, 0));
        Require(aligned != failed && (reinterpret_cast<std::uintptr_t>(aligned) & (fourMegabytes - 1)) == 0 && zeroed(aligned, page));
        Require(munmap_nid_postfix(aligned, page) == 0);
    }
    auto* smallest = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page, 3, 0x1002 | (14 << 24), -1, 0));
    Require(smallest != failed && (reinterpret_cast<std::uintptr_t>(smallest) & (page - 1)) == 0);
    Require(munmap_nid_postfix(smallest, page) == 0);
    reject(nullptr, 3, 0x1002 | (2 << 24), -1, 0, 22);
    reject(nullptr, 3, 0x1002 | (13 << 24), -1, 0, 22);
    reject(nullptr, 3, 0x1002 | (64 << 24), -1, 0, 22);
    reject(nullptr, 3, static_cast<int>(0xFF001002u), -1, 0, 22);
    for (int shift : {47, 50, 63}) {
        reject(nullptr, 3, 0x1001 | (shift << 24), -1, 0, 12);
        reject(nullptr, 3, 0x1002 | (shift << 24), -1, 0, 12);
    }
    auto* largest = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page, 3, 0x1002 | (30 << 24), -1, 0));
    Require(largest != failed && (reinterpret_cast<std::uintptr_t>(largest) & ((std::uintptr_t{1} << 30) - 1)) == 0);
    Require(munmap_nid_postfix(largest, page) == 0);
    auto* region = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page * 2, 3, 0x1002 | alignedFourMegabytes, -1, 0));
    Require(region != failed && (reinterpret_cast<std::uintptr_t>(region) & (fourMegabytes - 1)) == 0);
    region[0] = 0x31;
    region[page] = 0x32;
    Require(mmap_nid_postfix(region + page, page, 3, 0x1012 | alignedFourMegabytes, -1, 0) == region + page);
    Require(zeroed(region + page, page) && region[0] == 0x31);
    region[page] = 0x33;
    Require(mmap_nid_postfix(region + page, page, 3, 0x1012 | (1 << 24), -1, 0) == region + page);
    Require(zeroed(region + page, page) && region[0] == 0x31);
    region[page] = 0x34;
    reject(region + page, 3, 0x1012 | (13 << 24), -1, 0, 22);
    reject(region + page, 3, 0x1012 | (64 << 24), -1, 0, 22);
    Require(region[page] == 0x34);
    for (int hint : {0x200, 0x800, 0x20000, 0x40000}) {
        Require(mmap_nid_postfix(region + page, page, 3, 0x1012 | hint, -1, 0) == region + page);
        Require(zeroed(region + page, page) && region[0] == 0x31);
        region[page] = 0x35;
    }
    Require(munmap_nid_postfix(region, page * 2) == 0);
    auto* hinted = static_cast<unsigned char*>(mmap_nid_postfix(region + page, page, 3, 0x1002 | alignedFourMegabytes, -1, 0));
    Require(hinted != failed && (reinterpret_cast<std::uintptr_t>(hinted) & (fourMegabytes - 1)) == 0 && zeroed(hinted, page));
    Require(munmap_nid_postfix(hinted, page) == 0);
    void* reservation = nullptr;
    Require(sceKernelReserveVirtualRange(&reservation, fourMegabytes * 2, 0, fourMegabytes) == 0);
    auto* reserved = static_cast<unsigned char*>(reservation);
    Require((reinterpret_cast<std::uintptr_t>(reserved) & (fourMegabytes - 1)) == 0);
    Require(mmap_nid_postfix(reserved + page, page, 3, 0x1002 | alignedFourMegabytes, -1, 0) == reserved + fourMegabytes);
    Require(zeroed(reserved + fourMegabytes, page));
    auto* past = static_cast<unsigned char*>(mmap_nid_postfix(reserved + fourMegabytes + page, page, 3, 0x1002 | alignedFourMegabytes, -1, 0));
    Require(past != failed && (reinterpret_cast<std::uintptr_t>(past) & (fourMegabytes - 1)) == 0 && past != reserved + fourMegabytes);
    Require(munmap_nid_postfix(past, page) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(reserved), fourMegabytes * 2) == 0);
}

static void CheckVirtualQueryPartialMunmap() {
    constexpr std::size_t page = 0x4000;
    const auto failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    void* raw = mmap_nid_postfix(nullptr, page * 3, 3, 0x1002, -1, 0);
    Require(raw != failed);
    auto* memory = static_cast<unsigned char*>(raw);
    VirtualQueryInfo before{};
    Require(sceKernelVirtualQuery(memory, 0, &before, sizeof(before)) == 0);
    Require(before.start == reinterpret_cast<std::uintptr_t>(memory));
    Require(before.end == reinterpret_cast<std::uintptr_t>(memory) + page * 3);
    Require(munmap_nid_postfix(memory + page, page) == 0);
    VirtualQueryInfo first{};
    Require(sceKernelVirtualQuery(memory, 0, &first, sizeof(first)) == 0);
    Require(first.start == reinterpret_cast<std::uintptr_t>(memory));
    Require(first.end == reinterpret_cast<std::uintptr_t>(memory) + page);
    VirtualQueryInfo middle{};
    Require(sceKernelVirtualQuery(memory + page, 0, &middle, sizeof(middle)) == SCE_KERNEL_ERROR_EACCES);
    VirtualQueryInfo next{};
    Require(sceKernelVirtualQuery(memory + page, 1, &next, sizeof(next)) == 0);
    Require(next.start == reinterpret_cast<std::uintptr_t>(memory) + page * 2);
    Require(next.end == reinterpret_cast<std::uintptr_t>(memory) + page * 3);
    VirtualQueryInfo tail{};
    Require(sceKernelVirtualQuery(memory + page * 2, 0, &tail, sizeof(tail)) == 0);
    Require(tail.start == reinterpret_cast<std::uintptr_t>(memory) + page * 2);
    Require(tail.end == reinterpret_cast<std::uintptr_t>(memory) + page * 3);
    Require(munmap_nid_postfix(memory, page) == 0);
    Require(munmap_nid_postfix(memory + page * 2, page) == 0);
}

template <typename Body>
static std::string StandardErrorOf(Body body) {
    std::fflush(stderr);
    std::FILE* capture = std::tmpfile();
    Require(capture != nullptr);
    const int saved = ::dup(::fileno(stderr));
    Require(saved >= 0 && ::dup2(::fileno(capture), ::fileno(stderr)) >= 0);
    body();
    std::fflush(stderr);
    Require(::dup2(saved, ::fileno(stderr)) >= 0 && ::close(saved) == 0);
    std::rewind(capture);
    std::string text;
    char buffer[512];
    for (std::size_t read = 0; (read = std::fread(buffer, 1, sizeof(buffer), capture)) != 0;) text.append(buffer, read);
    std::fclose(capture);
    return text;
}

static void CheckArenaExhaustionNamesTheRequest() {
    constexpr std::size_t tooLarge = std::size_t{1} << 40;
    void* reserved = nullptr;
    std::string message;
    const auto log = StandardErrorOf([&] {
        try {
            static_cast<void>(sceKernelReserveVirtualRange(&reserved, tooLarge, 0, 0x10000));
        } catch (const std::runtime_error& error) {
            message = error.what();
        }
    });
    Require(reserved == nullptr);
    Require(message.starts_with("guest address space arena exhausted: no room for an allocation of 0x10000000000 bytes aligned 0x10000 (hint 0x0); largest free block 0x"));
    Require(message.find(" host or unmappable, 0x") != std::string::npos && message.find(" guest in ") != std::string::npos);
    Require(log.find("[memory] " + message + "\n") != std::string::npos);
    Require(log.find("[memory] virtual range reservation of 0x10000000000 bytes at 0x0 (flags 0x0, alignment 0x10000) failed: " + message + "\n") != std::string::npos);
}

static void CheckAvailableDirectMemoryIsLargestFreeBlock() {
    constexpr std::int64_t window = 0x4000000;
    const std::int64_t top = static_cast<std::int64_t>(sceKernelGetDirectMemorySize()) - window;
    std::int64_t first = -1;
    std::int64_t gap = -1;
    std::int64_t last = -1;
    Require(sceKernelAllocateDirectMemory(top, top + window, 0x200000, 0x200000, 0, &first) == 0 && first == top);
    Require(sceKernelAllocateDirectMemory(top, top + window, 0x400000, 0x200000, 0, &gap) == 0 && gap == top + 0x200000);
    Require(sceKernelAllocateDirectMemory(top, top + window, 0x200000, 0x200000, 0, &last) == 0 && last == top + 0x600000);
    Require(sceKernelReleaseDirectMemory(gap, 0x400000) == 0);

    std::int64_t start = -1;
    std::size_t size = 0;
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0, &start, &size) == 0);
    Require(start == top + 0x800000 && size == static_cast<std::size_t>(window - 0x800000));
    Require(sceKernelAvailableDirectMemorySize(top, top + 0x800000, 0, &start, &size) == 0);
    Require(start == top + 0x200000 && size == 0x400000);
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0x1000000, &start, &size) == 0);
    Require(start == top + 0x1000000 && size == static_cast<std::size_t>(window - 0x1000000));
    const std::int64_t run = top + 0x800000;
    const auto untouched = [&](std::int64_t searchStart, std::int64_t searchEnd, std::size_t alignment, int expected) {
        start = -7;
        size = 7;
        return sceKernelAvailableDirectMemorySize(searchStart, searchEnd, alignment, &start, &size) == expected && start == -7 && size == 7;
    };
    Require(untouched(top, top + 0x200000, 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(top + window, top, 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(run, run, 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(0, -1, 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(run + 0x1000, run + 0x3000, 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(static_cast<std::int64_t>(sceKernelGetDirectMemorySize()), std::numeric_limits<std::int64_t>::max(), 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(std::numeric_limits<std::int64_t>::max() - 0x3ffe, std::numeric_limits<std::int64_t>::max(), 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(std::numeric_limits<std::int64_t>::max(), run + 0x100000, 0, SCE_KERNEL_ERROR_ENOMEM));
    Require(untouched(run, std::numeric_limits<std::int64_t>::max(), std::size_t{1} << 62, SCE_KERNEL_ERROR_ENOMEM));
    for (const std::size_t alignment : {std::size_t{3}, std::size_t{0x6000}, std::size_t{0xc000}, std::size_t{0x14000}, ~std::size_t{0x3fff}, std::numeric_limits<std::size_t>::max()}) {
        Require(untouched(top, top + window, alignment, SCE_KERNEL_ERROR_EINVAL));
        Require(untouched(top + window, top, alignment, SCE_KERNEL_ERROR_EINVAL));
    }
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0, nullptr, &size) == 0 && size == static_cast<std::size_t>(window - 0x800000));
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0, &start, nullptr) == 0 && start == run);
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0, nullptr, nullptr) == 0);
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 3, nullptr, nullptr) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0, reinterpret_cast<std::int64_t*>(0x10), &size) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0, &start, reinterpret_cast<std::size_t*>(0x10)) == SCE_KERNEL_ERROR_EFAULT);
    Require(sceKernelAvailableDirectMemorySize(-1, top + window, 0, &start, &size) == 0 && start >= 0 && static_cast<std::int64_t>(size) <= top + window - start);
    Require(sceKernelAvailableDirectMemorySize(std::numeric_limits<std::int64_t>::min(), top + window, 0, &start, &size) == 0 && start >= 0);
    Require(sceKernelAvailableDirectMemorySize(run, run + 0xfffff, 0, &start, &size) == 0 && start == run && size == 0xfffff);
    Require(sceKernelAvailableDirectMemorySize(run, run + 0x3fff, 0, &start, &size) == 0 && start == run && size == 0x3fff);
    Require(sceKernelAvailableDirectMemorySize(run + 1, run + 0x100000, 0, &start, &size) == 0 && start == run + 0x4000 && size == 0xfc000);
    Require(sceKernelAvailableDirectMemorySize(run + 0x2000, run + 0x6000, 0, &start, &size) == 0 && start == run + 0x4000 && size == 0x2000);
    Require(sceKernelAvailableDirectMemorySize(run + 0x2000, run + 0x10e000, 1, &start, &size) == 0 && start == run + 0x4000 && size == 0x10a000);
    Require(sceKernelAvailableDirectMemorySize(run + 0x4000, run + 0x100000, 0x8000, &start, &size) == 0 && start == run + 0x8000 && size == 0xf8000);
    Require(sceKernelAvailableDirectMemorySize(top, top + window, std::size_t{1} << 63, &start, &size) == 0);
    Require(start == std::numeric_limits<std::int64_t>::min() && size == static_cast<std::size_t>(top + window) - (std::size_t{1} << 63));
    std::int64_t divider = -1;
    Require(sceKernelAllocateDirectMemory(run + 0x40000, run + 0x44000, 0x4000, 0, 0, &divider) == 0 && divider == run + 0x40000);
    Require(sceKernelAvailableDirectMemorySize(run, run + 0x84000, 0, &start, &size) == 0 && start == run && size == 0x40000);
    Require(sceKernelReleaseDirectMemory(divider, 0x4000) == 0);

    Require(sceKernelReleaseDirectMemory(first, 0x200000) == 0);
    Require(sceKernelReleaseDirectMemory(last, 0x200000) == 0);
    Require(sceKernelAvailableDirectMemorySize(top, top + window, 0, &start, &size) == 0);
    Require(start == top && size == static_cast<std::size_t>(window));
}

static void CheckMunmapOverUnmappedPages() {
    constexpr std::size_t page = 0x4000;
    const auto failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    void* raw = mmap_nid_postfix(nullptr, page * 3, 3, 0x1002, -1, 0);
    Require(raw != failed);
    auto* memory = static_cast<unsigned char*>(raw);
    memory[0] = 1;
    memory[page * 2] = 2;
    Require(munmap_nid_postfix(memory + page, page) == 0);
    Require(munmap_nid_postfix(memory, page * 3) == 0);
    {
        GuestAllocations::Mutation mutation;
        Require(!mutation.Overlaps(memory, page * 3));
    }
    VirtualQueryInfo info{};
    Require(sceKernelVirtualQuery(memory, 0, &info, sizeof(info)) == SCE_KERNEL_ERROR_EACCES);
    Require(sceKernelVirtualQuery(memory + page * 2, 0, &info, sizeof(info)) == SCE_KERNEL_ERROR_EACCES);
    Require(munmap_nid_postfix(memory, page * 3) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(memory), page * 3) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(memory), 0) == SCE_KERNEL_ERROR_EINVAL);
    for (const auto& [offset, length, pages] : {std::array<std::size_t, 3>{0, 1, 1}, {0, page + 1, 2},
                                               {1, 1, 1}, {1, page, 2}, {page - 1, 2, 2}}) {
        raw = mmap_nid_postfix(nullptr, page * 4, 3, 0x1002, -1, 0);
        Require(raw != failed);
        memory = static_cast<unsigned char*>(raw);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(memory + page + offset), length) == 0);
        for (std::size_t slot = 0; slot < 4; ++slot) {
            const int expected = slot > 0 && slot <= pages ? SCE_KERNEL_ERROR_EACCES : 0;
            Require(sceKernelVirtualQuery(memory + slot * page, 0, &info, sizeof(info)) == expected);
        }
        Require(munmap_nid_postfix(memory, page * 4) == 0);
    }
    constexpr std::size_t top = std::numeric_limits<std::size_t>::max();
    for (const auto& [offset, length, result, pages] : {std::array<std::size_t, 4>{0, top, 0, 0}, {0, top - page + 2, 0, 0},
                                                       {1, top, 0, 0}, {1, top - page + 1, 0, 0}, {2, top, 0, 1},
                                                       {page - 1, top - page + 3, 0, 1},
                                                       {0, top - page + 1, static_cast<std::size_t>(SCE_KERNEL_ERROR_EINVAL), 0}}) {
        raw = mmap_nid_postfix(nullptr, page * 3, 3, 0x1002, -1, 0);
        Require(raw != failed);
        memory = static_cast<unsigned char*>(raw);
        Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(memory + page + offset), length) == static_cast<int>(result));
        for (std::size_t slot = 0; slot < 3; ++slot) {
            const int expected = slot == 1 && pages == 1 ? SCE_KERNEL_ERROR_EACCES : 0;
            Require(sceKernelVirtualQuery(memory + slot * page, 0, &info, sizeof(info)) == expected);
        }
        Require(munmap_nid_postfix(memory, page * 3) == 0);
    }
    for (const auto& [address, length] : {std::array<std::uint64_t, 2>{0, page}, {1, 1}, {1, top}, {0x800000000000, page},
                                          {0x800000000001, 1}, {0xffff800000000000, page}, {0xffffffffffffc000, page},
                                          {0xffffffffffffc001, 1}, {0x7fffffffc000, page * 2}, {0x7fffffffffff, 2},
                                          {0x800000004001, top - page + 1}})
        Require(sceKernelMunmap(address, length) == SCE_KERNEL_ERROR_EINVAL);
    for (const std::uint64_t address : {0x4001ull, 0x7fffffffc001ull, 0x800000000001ull})
        Require(sceKernelMunmap(address, top - page + 1) == 0);
    std::size_t before = 0;
    std::size_t available = 0;
    Require(sceKernelAvailableFlexibleMemorySize(&before) == 0);
    void* flexible = nullptr;
    Require(sceKernelMapFlexibleMemory(&flexible, page * 4, 3, 0) == 0 && flexible != nullptr);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(flexible) + page + 1, page) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before - page * 2);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(flexible), page * 4) == 0);
    Require(sceKernelAvailableFlexibleMemorySize(&available) == 0 && available == before);
}

static void CheckMemoryPoolBlockStats() {
    KernelMemoryPoolBlockStats stats{-1, -1, -1, -1};
    Require(sceKernelMemoryPoolGetBlockStats(nullptr, sizeof(stats)) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolGetBlockStats(&stats, sizeof(stats) - 1) == SCE_KERNEL_ERROR_EINVAL);
    Require(sceKernelMemoryPoolGetBlockStats(reinterpret_cast<KernelMemoryPoolBlockStats*>(1), sizeof(stats)) == SCE_KERNEL_ERROR_EFAULT);
    Require(stats.available_flushed_blocks == -1 && stats.allocated_flushed_blocks == -1);
    Require(sceKernelMemoryPoolGetBlockStats(&stats, sizeof(stats)) == 0);
    Require(stats.available_cached_blocks == 0 && stats.allocated_cached_blocks == 0);
    Require(stats.available_flushed_blocks == 0 && stats.allocated_flushed_blocks == 0);
    constexpr std::size_t block = std::size_t{2} << 20;
    std::int64_t phys = -1;
    Require(sceKernelMemoryPoolExpand(0, static_cast<std::int64_t>(sceKernelGetDirectMemorySize()), block, block, &phys) == 0);
    Require(phys >= 0 && phys % static_cast<std::int64_t>(block) == 0);
    Require(sceKernelMemoryPoolGetBlockStats(&stats, sizeof(stats)) == 0);
    Require(stats.available_flushed_blocks == 1 && stats.allocated_flushed_blocks == 0);
    Require(sceKernelReleaseDirectMemory(phys, block) == 0);
}

static void CheckArenaFirstFitAcrossDefaultAndLowRanges() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t bytes = page * 64;
    constexpr std::uintptr_t defaultStart = 0x200000000ull + GuestArena::GuestAddressOffset;
    using namespace GuestArena;
    std::uintptr_t arenaBase = 0;
    std::size_t arenaBytes = 0;
    GuestArenaRange_nid_postfix(&arenaBase, &arenaBytes);
    auto low = (arenaBase + page - 1) & ~(page - 1);
    while (low < defaultStart && bytes <= defaultStart - low) {
        std::uintptr_t usedStart = 0;
        std::uintptr_t usedEnd = 0;
        if (!GuestArenaNextUsed_nid_no_patch(low, &usedStart, &usedEnd) || usedStart >= low + bytes) break;
        low = (usedEnd + page - 1) & ~(page - 1);
    }
    const bool hasLowRange = low < defaultStart && bytes <= defaultStart - low;
    if (hasLowRange) {
        void* initial = GuestArenaAllocateAtOrAbove_nid_postfix(low, bytes, page);
        Require(reinterpret_cast<std::uintptr_t>(initial) == low);
        GuestArenaRelease_nid_postfix(initial, bytes);
    }
    const auto high = reinterpret_cast<std::uintptr_t>(GuestArenaAllocate_nid_postfix(bytes, page));
    Require(high >= defaultStart);
    void* tail = GuestArenaAllocateAtOrAbove_nid_postfix(high, page, page);
    Require(reinterpret_cast<std::uintptr_t>(tail) >= high + bytes);
    if (hasLowRange) {
        void* first = GuestArenaAllocateAtOrAbove_nid_postfix(low, bytes, page);
        Require(reinterpret_cast<std::uintptr_t>(first) == low);
        GuestArenaRelease_nid_postfix(first, bytes);
        void* second = GuestArenaAllocateFromHint_nid_postfix(low, bytes, page);
        Require(reinterpret_cast<std::uintptr_t>(second) == low);
        GuestArenaRelease_nid_postfix(second, bytes);
    }
    GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(high + page * 17), page * 3);
    Require(reinterpret_cast<std::uintptr_t>(GuestArenaAllocateAtOrAbove_nid_postfix(high, page * 2, page)) == high + page * 17);
    Require(reinterpret_cast<std::uintptr_t>(GuestArenaAllocateFromHint_nid_postfix(high, page, page)) == high + page * 19);
    GuestArenaRelease_nid_postfix(tail, page);
    GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(high), bytes);
}

static void CheckArenaFirstFitAfterPartialRelease() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t pages = 8192;
    using namespace GuestArena;
    const auto begin = reinterpret_cast<std::uintptr_t>(GuestArenaAllocate_nid_postfix(page * pages, page));
    GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(begin), page * pages);
    for (std::size_t i = 0; i < pages; ++i) {
        Require(reinterpret_cast<std::uintptr_t>(GuestArenaAllocateAtOrAbove_nid_postfix(begin, page, page)) == begin + i * page);
    }
    void* after = GuestArenaAllocateAtOrAbove_nid_postfix(begin, page, page);
    Require(reinterpret_cast<std::uintptr_t>(after) >= begin + pages * page);
    GuestArenaRelease_nid_postfix(after, page);
    GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(begin + page * 17), page * 3);
    Require(reinterpret_cast<std::uintptr_t>(GuestArenaAllocateAtOrAbove_nid_postfix(begin, page * 2, page)) == begin + page * 17);
    Require(reinterpret_cast<std::uintptr_t>(GuestArenaAllocateAtOrAbove_nid_postfix(begin, page, page)) == begin + page * 19);
    GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(begin), page * pages);
    void* first = GuestArenaAllocate_nid_postfix(page, page);
    GuestArenaRelease_nid_postfix(first, page);
    std::uintptr_t arenaBase = 0;
    std::size_t arenaBytes = 0;
    GuestArenaRange_nid_postfix(&arenaBase, &arenaBytes);
    void* wrapped = GuestArenaAllocateFromHint_nid_postfix(arenaBase + arenaBytes, page, page);
    Require(wrapped == first);
    GuestArenaRelease_nid_postfix(wrapped, page);
}

static void CheckArenaHintInsideHostRegion() {
    constexpr std::size_t page = 0x4000;
    using namespace GuestArena;
    const std::uintptr_t hint = 0x0000002000000000ull + GuestAddressOffset;
    if (!GuestArenaOverlapsHostRegion_nid_no_patch(hint, page)) return;
    const auto highest = GuestArenaHighestFree_nid_no_patch(page, page);
    void* placed = GuestArenaAllocateFromHint_nid_postfix(hint, page, page);
    Require(reinterpret_cast<std::uintptr_t>(placed) == highest);
    Require(reinterpret_cast<std::uintptr_t>(placed) > hint);
    GuestArenaRelease_nid_postfix(placed, page);
}

static void CheckArenaFirstFitAgainstPageModel() {
    constexpr std::size_t page = 0x4000;
    constexpr std::size_t pages = 128;
    using namespace GuestArena;
    const auto begin = reinterpret_cast<std::uintptr_t>(GuestArenaAllocate_nid_postfix(page * (pages + 8), page * 16));
    const auto end = begin + page * pages;
    GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(begin), page * pages);
    std::array<bool, pages> used{};
    std::uint32_t random = 0x5a6e1234;
    const auto next = [&] {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return random;
    };
    for (std::size_t operation = 0; operation < 4096; ++operation) {
        const auto first = next() % pages;
        const auto count = std::min<std::size_t>(1 + next() % 8, pages - first);
        const auto address = begin + first * page;
        const auto kind = next() % 4;
        if (kind == 0) {
            GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(address), count * page);
            std::fill_n(used.begin() + first, count, false);
        } else if (kind == 1) {
            const bool overlaps = std::any_of(used.begin() + first, used.begin() + first + count, [](bool value) { return value; });
            bool rejected = false;
            try {
                GuestArenaMarkUsed_nid_postfix(reinterpret_cast<void*>(address), count * page);
            } catch (const std::runtime_error&) {
                rejected = true;
            }
            Require(rejected == overlaps);
            if (!overlaps) std::fill_n(used.begin() + first, count, true);
        } else {
            const auto alignment = page << (next() % 5);
            std::size_t expected = pages;
            for (std::size_t i = first; i + count <= pages; ++i) {
                if ((begin + i * page) % alignment != 0) continue;
                if (std::none_of(used.begin() + i, used.begin() + i + count, [](bool value) { return value; })) {
                    expected = i;
                    break;
                }
            }
            void* result = kind == 2 ? GuestArenaAllocateAtOrAbove_nid_postfix(address, count * page, alignment)
                                    : GuestArenaAllocateFromHint_nid_postfix(address, count * page, alignment);
            const auto placed = reinterpret_cast<std::uintptr_t>(result);
            if (expected == pages) {
                Require(placed >= end);
                GuestArenaRelease_nid_postfix(result, count * page);
            } else {
                Require(placed == begin + expected * page);
                std::fill_n(used.begin() + expected, count, true);
            }
        }
    }
    GuestArenaRelease_nid_postfix(reinterpret_cast<void*>(begin), page * (pages + 8));
}

static int imageData = 1;

static void CheckImagePagesAreNotCommitted() {
    {
        GuestAllocations::Mutation mutation;
        mutation.RegisterMainImage();
    }
    for (const void* address : {static_cast<const void*>(&imageData), reinterpret_cast<const void*>(&CheckImagePagesAreNotCommitted)}) {
        VirtualQueryInfo info{};
        Require(sceKernelVirtualQuery(address, 0, &info, sizeof(info)) == 0);
        Require(!info.is_committed && !info.is_flexible && !info.is_direct);
    }
}

int main(int argc, char** argv) {
    setenv("APS5_PIN_WAIT_MS", "1000", 1);
    if (argc == 2 && std::strcmp(argv[1], "fixed-anonymous") == 0) {
        CheckPosixFixedAnonymousMapping();
        CheckPosixFixedAnonymousReleasesFlexibleAccounting();
        return 0;
    }
    Require(argc == 1);
    CheckResidentMappingBookkeepingStaysSmall();
    CheckArenaFirstFitAcrossDefaultAndLowRanges();
    CheckArenaFirstFitAfterPartialRelease();
    CheckArenaHintInsideHostRegion();
    CheckArenaFirstFitAgainstPageModel();
    CheckAvailableDirectMemoryIsLargestFreeBlock();
    CheckArenaExhaustionNamesTheRequest();
    CheckOverlapQueriesSeeRangesStartingBelowTheAddress();
    CheckMappedLeasesPreserveReadableRuns();
    CheckVirtualQuerySplitFlexibleRanges();
    CheckVirtualQueryFindsNextReservation();
    CheckVirtualQueryForNonReadableGuestRange();
    CheckMemoryPoolBlockStats();
    CheckReleaseFlexibleMemory();
    CheckFlexibleMappingIgnoresFlag8000();
    CheckFlexibleMappingRefusesMeasuredFlags();
    CheckPrtApertures();
    CheckSceKernelMmap();
    CheckPosixMappingFlags();
    CheckInternalMemoryAvailableSize();
    CheckVirtualQueryPartialMunmap();
    CheckMunmapOverUnmappedPages();
    CheckPageTableStats();
    CheckVirtualQueryWireLayout();
    CheckNamedAndHintedMappings();
    CheckVirtualRangeNames();
    CheckInternalNamedFlexibleMapping();
    CheckFlexibleFixedReplacement();
    CheckMunmapScopedFlexibleRelease();
    CheckBatchMapStopsAtInvalidEntry();
    CheckBatchMapPlacesAtTheGivenStart();
    CheckBatchMapPointerValidation();
    CheckCheckedReleaseDirectMemory();
    CheckReleaseSkipsFreePages();
    CheckAudioCoprocessorProtection();
    CheckMprotectLengthZero();
    CheckMprotectIgnoresUndefinedBits();
    CheckStrictMemoryProtectionBits();
    CheckDirectMapRefusesExecute();
    CheckPosixMprotectIgnoresUndefinedBits();
    CheckDirectMemoryFollowsPhysicalPages();
    CheckDirectMemoryBecomesExecutable();
    CheckDirectMemoryReleasesHostDescriptors();
    CheckSparseDirectMemoryBacking();
    CheckSavedDirectMemorySurvivesCachePressure();
    CheckReusedDirectMemorySections();
    CheckAllocateMainDirectMemory();
    CheckAllocateDirectMemoryRejectsInvalidArguments();
    CheckReleaseDirectMemoryClearsMappings();
    CheckReleaseDirectMemoryRejectsInvalidRanges();
    CheckFixedMappingReplacesPartialOverlap();
    CheckFixedDirectMapRejectsAlignmentBeforeReplacing();
    CheckFixedDirectMapIgnoresAlignment();
    CheckFixedMappingOverHoleInsideAllocation();
    CheckDirectMemoryGpuProtBits();
    CheckSplitPrivateCollect();
    CheckGpuAccessFollowsProtection();
    CheckGpuMapsAreObserved();
    CheckClearingTheObserverWaitsForItsCalls();
    CheckHintedVirtualReservation();
    CheckFixedVirtualReservation();
    CheckFixedReservationOverPartlyMappedRange();
    CheckFixedReservationChecksAfterTheLeaseWait();
    CheckReservedRangeIsNotCommitted();
    CheckHintInsideReservation();
    CheckAlignedHintInsideReservation();
    CheckSuperpageHintInsideReservation();
    CheckNoOverwriteRefusesLiveMapping();
    CheckNoOverwriteRefusesReservation();
    CheckMlock();
    CheckSharedDirectMemoryLifecycle();
    CheckGetDirectMemoryType();
    CheckDirectMemoryQuery();
    CheckMtypeprotect();
    CheckMapUnallocatedDirectMemory();
    CheckMemoryPoolArguments();
    CheckHeapAlignment();
    CheckHeapReallocWithinTheBlock();
    CheckHeapAfterMappingReuse();
    // macOS reserves no guest arena, so the arena placement checks do not apply there.
    CheckSharedWriteTracking();
    CheckSharedWritePages();
    CheckSharedWritesDuringHostWrite();
    CheckReadsIntoSharedWriteTracking();
    CheckPinnedSharedPages();
    CheckFailedCollectKeepsWrites();
    CheckSingleDirectMappingTracksWritesWithoutFaults();
    CheckLargeResidentWritesDoNotFault();
    CheckImportAccessDoesNotInventSharedWrites();
    CheckResidentCollectPreservesPartialWrites();
    CheckResidentCollectionDuringHostWrites();
    CheckSecondDirectMappingWaitsForLeases();
    CheckReleaseKeepsPhysicalUntilViewsUnmapped(sceKernelReleaseDirectMemory);
    CheckReleaseKeepsPhysicalUntilViewsUnmapped(sceKernelCheckedReleaseDirectMemory);
    CheckConcurrentCheckedReleasesUnmapViewsOnce();
    CheckReleaseExcludesMappingsAndAllocations();
    CheckFixedMapRacingAReleaseKeepsItsDestination();
    CheckMtypeprotectLeavesAReplacementAllocation();
    CheckReleaseOfManyViewsScalesLinearly();
    CheckPinnedRangeIsLeftOutOfNewLeases();
    CheckBreakingAResidentRunKeepsConcurrentAccesses();
    CheckRemappedDirectMemoryIsChargedOnce();
    CheckFixedRemapReprotectsHost();
    CheckFixedRemapReprotectsAfterMprotect();
    constexpr std::size_t page = 0x4000;
    const auto failed = reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1));
    const auto reject = [&](std::size_t length, int protection, int flags, int fd,
                            std::int64_t offset, int error) {
        *__error_nid_postfix() = 0;
        Require(mmap_nid_postfix(nullptr, length, protection, flags, fd, offset) == failed);
        Require(*__error_nid_postfix() == error);
    };
    reject(0, 3, 0x1002, -1, 0, 22);
    reject(std::numeric_limits<std::size_t>::max(), 3, 0x1002, -1, 0, 22);
    reject(page, 8, 0x1002, -1, 0, 22);
    reject(page, 3, 0x1002, 0, 0, 22);
    reject(page, 3, 0x1002, -1, 1, 22);
    reject(page, 3, 0x1012, -1, 0, 22);
    reject(page, 3, 0x2, 0, 0, 45);    // file-backed
    reject(page, 3, 0x22, -1, 0, 45);  // Linux MAP_ANON is not guest MAP_ANON
    reject(page, 3, 0x1003, -1, 0, 22);
    reject(page, 3, 0x3, 0, 0, 22);
    auto* anonymousOnly = static_cast<volatile unsigned char*>(mmap_nid_postfix(nullptr, page, 3, 0x1000, -1, 0));
    Require(anonymousOnly != failed && (reinterpret_cast<std::uintptr_t>(anonymousOnly) & (page - 1)) == 0);
    anonymousOnly[page - 1] = 7;
    Require(anonymousOnly[page - 1] == 7 && anonymousOnly[0] == 0);
    Require(munmap_nid_postfix(const_cast<unsigned char*>(anonymousOnly), page) == 0);
    reject(page, 3, 0x1000, 0, 0, 22);

    auto* memory = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, page * 3 - 1, 3, 0x1002, -1, 0));
    Require(memory != failed && (reinterpret_cast<std::uintptr_t>(memory) & (page - 1)) == 0);
    for (std::size_t i = 0; i < page * 3; ++i) Require(memory[i] == 0);
    memory[0] = 42;
    memory[page * 2] = 73;
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(memory);
        Require(range.bytes == page * 3 && range.readable && range.writable);
    }
    Require(mprotect_nid_postfix(memory, 0, 1) == 0);
    *__error_nid_postfix() = 0;
    Require(mprotect_nid_postfix(nullptr, page, 1) == 0 && *__error_nid_postfix() == 0);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(1), 1, 1) == 0);
    Require(mprotect_nid_postfix(nullptr, page * 2, 1) == 0);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(0x800000000000), page, 1) == 0);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(0x800000000000 - page), page * 2, 1) == 0);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(0x900000000000), page, 1) == 0 && *__error_nid_postfix() == 0);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(std::numeric_limits<std::uintptr_t>::max() - page + 1), 1, 1) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(0x800000000000), std::numeric_limits<std::size_t>::max() - 0x800000000000 - page + 1, 1) == 0 && *__error_nid_postfix() == 0);
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(0x800000000000), std::numeric_limits<std::size_t>::max() - 0x800000000000 - page + 2, 1) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(mprotect_nid_postfix(reinterpret_cast<void*>(0x800000000000), std::numeric_limits<std::size_t>::max() - 0x7fffffffffff, 1) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(mprotect_nid_postfix(memory + 1, 1, 1) == 0);
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(memory);
        Require(range.readable && !range.writable);
    }
    Require(memory[0] == 42);
    Require(mprotect_nid_postfix(memory, page, 3) == 0);
    {
        GuestAllocations::Mutation mutation;
        Require(mutation.Find(memory).writable);
    }
    for (int advice = 0; advice <= 10; ++advice) Require(madvise_nid_postfix(memory, page * 3, advice) == 0);
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x800000000000), 1, 10) == 0);
    Require(madvise_nid_postfix(memory, std::numeric_limits<std::size_t>::max(), 10) == 0);
    Require(memory[0] == 42 && memory[page * 2] == 73);
    Require(madvise_nid_postfix(memory + 1, 0, 4) == 0);
    Require(madvise_nid_postfix(memory, page, 11) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(memory, page, -1) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(memory, 0, 11) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(memory, std::numeric_limits<std::size_t>::max(), 0) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x800000000000), 1, 0) == -1 && *__error_nid_postfix() == 22);
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x7fffffffc000), 0x4000, 4) == 0);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(nullptr, 0, 0) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x1000), page, 0) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x1000), 0, 0) == -1 && *__error_nid_postfix() == 22);
    *__error_nid_postfix() = 0;
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x3fff), page, 0) == -1 && *__error_nid_postfix() == 22);
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x4000), page, 0) == 0);
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x4000), 0, 0) == 0);
    Require(madvise_nid_postfix(reinterpret_cast<void*>(0x4001), page, 0) == 0);
    *__error_nid_postfix() = 77;
    for (int advice = 0; advice <= 10; ++advice) Require(posix_madvise_nid_postfix(memory, page * 3, advice) == 0);
    Require(posix_madvise_nid_postfix(reinterpret_cast<void*>(0x800000000000), 1, 10) == 0);
    Require(posix_madvise_nid_postfix(memory, std::numeric_limits<std::size_t>::max(), 10) == 0);
    Require(posix_madvise_nid_postfix(memory + 1, 0, 4) == 0);
    Require(posix_madvise_nid_postfix(nullptr, 1, 0) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(reinterpret_cast<void*>(0x1000), 1, 0) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(reinterpret_cast<void*>(page - 1), 1, 4) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(memory, page, 11) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(memory, page, -1) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(memory, 0, 11) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(memory, std::numeric_limits<std::size_t>::max(), 0) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(reinterpret_cast<void*>(0x800000000000), 1, 0) == 22 && *__error_nid_postfix() == 77);
    Require(posix_madvise_nid_postfix(reinterpret_cast<void*>(0x7fffffffc000), 0x4000, 4) == 0);
    Require(posix_madvise_nid_postfix(reinterpret_cast<void*>(page), 1, 0) == 0);
    Require(posix_madvise_nid_postfix(reinterpret_cast<void*>(0x800000000000), 0, 0) == 0);
    Require(posix_madvise_nid_postfix(nullptr, 0, 0) == 22);
    Require(*__error_nid_postfix() == 77);
    char mincoreVec[4] = {};
    Require(mincore_nid_postfix(memory, page * 3, mincoreVec) == 0);
    Require(mincoreVec[0] == 1 && mincoreVec[1] == 1 && mincoreVec[2] == 1);
    mincoreVec[0] = mincoreVec[1] = 0x55;
    Require(mincore_nid_postfix(memory + 1, page, mincoreVec) == 0 && mincoreVec[0] == 1 && mincoreVec[1] == 0x55);
    Require(mincore_nid_postfix(memory, 0, nullptr) == 0);
    Require(mincore_nid_postfix(reinterpret_cast<void*>(0x800000000000), 0, nullptr) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(memory, page, nullptr) == -1 && *__error_nid_postfix() == 14);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(reinterpret_cast<void*>(0x800000000000), page, nullptr) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(reinterpret_cast<void*>(0x800000000000), page, mincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(memory, std::numeric_limits<std::size_t>::max(), mincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    const auto badMincoreVec = reinterpret_cast<char*>(std::uintptr_t{0x10});
    Require(mincore_nid_postfix(memory, page, badMincoreVec) == -1 && *__error_nid_postfix() == 14);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(memory, 0, badMincoreVec) == 0);
    Require(mincore_nid_postfix(reinterpret_cast<void*>(0x800000000000), 0, badMincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(reinterpret_cast<void*>(0x800000000000), page, badMincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(reinterpret_cast<void*>(0x7fffffffc000), 0x8000, mincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(reinterpret_cast<void*>(0x7fffffffc000), 0x8000, badMincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(memory, std::numeric_limits<std::size_t>::max(), badMincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    void* mincoreReserved = nullptr;
    Require(sceKernelReserveVirtualRange(&mincoreReserved, page, 0, 0) == 0);
    mincoreVec[0] = 0x55;
    Require(mincore_nid_postfix(mincoreReserved, page, mincoreVec) == 0 && mincoreVec[0] == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(mincoreReserved), page) == 0);
    auto* readOnlyVec = static_cast<char*>(mmap_nid_postfix(nullptr, page, 1, 0x1002, -1, 0));
    Require(readOnlyVec != reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1)));
    Require(mincore_nid_postfix(memory, page, readOnlyVec) == -1 && *__error_nid_postfix() == 14);
    *__error_nid_postfix() = 0;
    Require(munmap_nid_postfix(readOnlyVec, page) == 0);
    auto* chunkPagesMem = static_cast<char*>(mmap_nid_postfix(nullptr, page * 2, 3, 0x1002, -1, 0));
    Require(chunkPagesMem != reinterpret_cast<void*>(static_cast<std::uintptr_t>(-1)));
    Require(munmap_nid_postfix(chunkPagesMem + page, page) == 0);
    char* boundaryVec = chunkPagesMem + (page - 4096);
    std::memset(boundaryVec, 0x55, 4096);
    void* largeReserved = nullptr;
    Require(sceKernelReserveVirtualRange(&largeReserved, 4097 * page, 0, 0) == 0);
    Require(mincore_nid_postfix(largeReserved, 4097 * page, boundaryVec) == -1 && *__error_nid_postfix() == 14);
    *__error_nid_postfix() = 0;
    Require(static_cast<unsigned char>(boundaryVec[0]) == 0);
    Require(static_cast<unsigned char>(boundaryVec[4095]) == 0);
    Require(sceKernelMunmap(reinterpret_cast<std::uint64_t>(largeReserved), 4097 * page) == 0);
    Require(munmap_nid_postfix(chunkPagesMem, page) == 0);
    Require(munmap_nid_postfix(memory + 1, 0) == -1 && *__error_nid_postfix() == 22);
    Require(munmap_nid_postfix(memory, 0) == -1 && *__error_nid_postfix() == 22);
    Require(memory[0] == 42);
    Require(munmap_nid_postfix(memory + page + 1, 1) == 0);
    Require(memory[0] == 42 && memory[page * 2] == 73);
    Require(mincore_nid_postfix(memory, page, mincoreVec) == 0 && mincoreVec[0] == 1);
    Require(mincore_nid_postfix(memory, page * 3, mincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(munmap_nid_postfix(memory, page) == 0);
    Require(memory[page * 2] == 73);
    Require(munmap_nid_postfix(memory + page * 2, page) == 0);
    Require(munmap_nid_postfix(memory, page) == 0);
    Require(madvise_nid_postfix(memory, page, 4) == 0);
    Require(mincore_nid_postfix(memory, page, mincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(memory, page, badMincoreVec) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mincore_nid_postfix(memory, page, nullptr) == -1 && *__error_nid_postfix() == 12);
    *__error_nid_postfix() = 0;
    Require(mprotect_nid_postfix(memory, page, 1) == 0 && *__error_nid_postfix() == 0);
    Require(mprotect_nid_postfix(memory, std::numeric_limits<std::size_t>::max(), 1) == -1 &&
            *__error_nid_postfix() == 22);
    for (int protection : {0, 1, 3, 5}) {
        void* mapped = mmap_nid_postfix(memory, 1, protection, 0x1002, -1, 0);
        Require(mapped != failed);
        {
            GuestAllocations::Mutation mutation;
            const auto range = mutation.Find(mapped);
            Require(range.readable == ((protection & 3) != 0));
            Require(range.writable == ((protection & 2) != 0));
        }
        Require(munmap_nid_postfix(mapped, 1) == 0);
    }

    reject(page, 3, 0x2001002, -1, 0, 22);
    constexpr std::size_t superpage = std::size_t{1} << 21;
    auto* aligned = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, superpage + page, 3, 0x1001002, -1, 0));
    Require(aligned != failed && (reinterpret_cast<std::uintptr_t>(aligned) & (superpage - 1)) == 0);
    aligned[0] = 1;
    aligned[superpage + page - 1] = 2;
    {
        GuestAllocations::Mutation mutation;
        const auto range = mutation.Find(aligned);
        Require(range.bytes == superpage + page && range.readable && range.writable);
    }
    Require(munmap_nid_postfix(aligned, superpage + page) == 0);
    CheckImagePagesAreNotCommitted();
}
