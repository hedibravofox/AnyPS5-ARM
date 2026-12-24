#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "SceTypes.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

static void Require(bool value) { if (!value) std::abort(); }

int main() {
    for (const int operation : {2, 5, 6, 12, 127, 133, 134, 1000, -1}) {
        *__error_nid_postfix() = 0;
        Require(sysarch(operation, nullptr) == -1 && *__error_nid_postfix() == 22);
    }
    for (const int operation : {3, 4, 11, 132}) {
        *__error_nid_postfix() = 0;
        Require(sysarch(operation, nullptr) == -1 && *__error_nid_postfix() == 14);
    }
    struct {
        std::uint32_t start;
        std::uint32_t descsLow;
        std::uint32_t descsHigh;
        std::uint32_t num;
    } ldt{};
    static_assert(sizeof(ldt) == 16);
    static std::uint64_t descriptor = 0;
    for (const int operation : {0, 1}) {
        for (void* const argument : {static_cast<void*>(&ldt), static_cast<void*>(nullptr), reinterpret_cast<void*>(std::uintptr_t{0x10})}) {
            for (const std::uint32_t count : {0u, 4u, 513u}) {
                ldt = {};
                ldt.start = count == 0 ? 3 : 0;
                ldt.num = count;
                const auto address = reinterpret_cast<std::uintptr_t>(&descriptor);
                ldt.descsLow = static_cast<std::uint32_t>(address);
                ldt.descsHigh = static_cast<std::uint32_t>(address >> 32);
                *__error_nid_postfix() = 0;
                Require(sysarch(operation, argument) == -1 && *__error_nid_postfix() == 22);
            }
        }
    }
    std::uint32_t ports[3] = {0x60, 5, 1};
    Require(sysarch(3, ports) == 0 && ports[0] == 0x60 && ports[1] == 0 && ports[2] == 1);
    std::uint32_t outsidePorts[3] = {65536, 5, 1};
    *__error_nid_postfix() = 0;
    Require(sysarch(3, outsidePorts) == -1 && *__error_nid_postfix() == 22 && outsidePorts[1] == 5);
    *__error_nid_postfix() = 0;
    Require(sysarch(4, ports) == -1 && *__error_nid_postfix() == 1);
    struct {
        std::uint64_t address;
        std::int32_t length;
        std::int32_t pad;
    } xfpu{};
    static_assert(sizeof(xfpu) == 16);
    std::uint32_t xfpu32[2]{};
    std::uint8_t state[64]{};
    for (const std::int32_t length : {1024, 2048, 4096, 8192, -1}) {
        xfpu = {reinterpret_cast<std::uintptr_t>(state), length, 0};
        *__error_nid_postfix() = 0;
        Require(sysarch(132, &xfpu) == -1 && *__error_nid_postfix() == 22);
        xfpu32[1] = static_cast<std::uint32_t>(length);
        *__error_nid_postfix() = 0;
        Require(sysarch(11, xfpu32) == -1 && *__error_nid_postfix() == 22);
    }
    xfpu = {0, 0, 0};
    Require(sysarch(132, &xfpu) == 0);
    xfpu = {reinterpret_cast<std::uintptr_t>(state), 0, 0};
    Require(sysarch(132, &xfpu) == 0);
    xfpu32[0] = 0;
    xfpu32[1] = 0;
    Require(sysarch(11, xfpu32) == 0);
    xfpu = {0, 64, 0};
    *__error_nid_postfix() = 0;
    Require(sysarch(132, &xfpu) == -1 && *__error_nid_postfix() == 14);
    xfpu32[1] = 64;
    *__error_nid_postfix() = 0;
    Require(sysarch(11, xfpu32) == -1 && *__error_nid_postfix() == 14);
    xfpu = {0, 512, 0};
    *__error_nid_postfix() = 0;
    Require(sysarch(132, &xfpu) == -1 && *__error_nid_postfix() == 14);
    xfpu32[1] = 512;
    *__error_nid_postfix() = 0;
    Require(sysarch(11, xfpu32) == -1 && *__error_nid_postfix() == 14);
    for (const int operation : {11, 132}) {
        *__error_nid_postfix() = 0;
        Require(sysarch(operation, reinterpret_cast<void*>(std::uintptr_t{0x10})) == -1 && *__error_nid_postfix() == 14);
    }
    constexpr std::size_t page = 0x4000;
    auto* const pages = static_cast<unsigned char*>(mmap_nid_postfix(nullptr, 2 * page, 3, 0x1002, -1, 0));
    Require(pages != reinterpret_cast<unsigned char*>(static_cast<std::uintptr_t>(-1)) && mprotect_nid_postfix(pages + page, page, 0) == 0);
    std::memset(pages + page - 12, 0, 12);
    *__error_nid_postfix() = 0;
    Require(sysarch(132, pages + page - 12) == -1 && *__error_nid_postfix() == 14);
    Require(sysarch(11, pages + page - 8) == 0);
    Require(munmap_nid_postfix(pages, 2 * page) == 0);
    return 0;
}
