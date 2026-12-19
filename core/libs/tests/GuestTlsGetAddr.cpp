#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "SceTypes.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#include <link.h>
#include <sys/mman.h>

namespace {

using Cell = std::uint32_t;
constexpr Cell Initial = 0x5ca1ab1e;
thread_local Cell Value = Initial;

struct Module {
    std::size_t id = 0;
    void* data = nullptr;
};

Module MainModule() {
    Module module;
    dl_iterate_phdr([](dl_phdr_info* info, std::size_t, void* out) {
        auto& found = *static_cast<Module*>(out);
        found = {info->dlpi_tls_modid, info->dlpi_tls_data};
        return 1;
    }, &module);
    return module;
}

KernelTlsIndex CellIndex() {
    const auto module = MainModule();
    return {module.id, static_cast<std::uint64_t>(reinterpret_cast<char*>(&Value) - static_cast<char*>(module.data))};
}

Cell* ThreadCell() { return &Value; }

}

namespace {

std::atomic<int> HostReadHookCalls{0};

void CountHostReadHook(std::uintptr_t, std::size_t) {
    HostReadHookCalls.fetch_add(1, std::memory_order_relaxed);
    errno = EINVAL;
}

void Require(bool value) { if (!value) std::abort(); }

}

int main() {
    const auto index = CellIndex();
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(&CountHostReadHook);
    auto* own = static_cast<Cell*>(__tls_get_addr_nid_postfix(&index));
    Require(own == ThreadCell() && *own == Initial);
    Require(HostReadHookCalls.load(std::memory_order_relaxed) == 0);
    *own = 7;
    Cell* other = nullptr;
    Cell seen = 1;
    std::thread([&] {
        other = static_cast<Cell*>(__tls_get_addr_nid_postfix(&index));
        Require(other == ThreadCell());
        seen = *other;
        *other = 9;
    }).join();
    Require(other != own && seen == Initial && *own == 7);
    Require(HostReadHookCalls.load(std::memory_order_relaxed) == 0);
    *own = Initial;
    bool threw = false;
    try { __tls_get_addr_nid_postfix(nullptr); } catch (const std::invalid_argument&) { threw = true; }
    Require(threw);

    constexpr std::size_t Page = 0x4000;
    auto* memory = static_cast<char*>(mmap(nullptr, Page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(memory != MAP_FAILED);
    KernelTlsIndex guest{};
    std::memcpy(memory, &guest, sizeof(guest));
    Require(mprotect(memory, Page, PROT_NONE) == 0);
    errno = EAGAIN;
    bool unreadableThrew = false;
    try { __tls_get_addr_nid_postfix(reinterpret_cast<const KernelTlsIndex*>(memory)); } catch (const std::invalid_argument&) { unreadableThrew = true; }
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    Require(unreadableThrew);
    Require(errno == EAGAIN);
    Require(HostReadHookCalls.load(std::memory_order_relaxed) == 0);
}
