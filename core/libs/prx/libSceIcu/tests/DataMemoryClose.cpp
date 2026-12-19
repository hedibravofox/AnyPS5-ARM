#include "prx/libSceIcu/libSceIcu.hpp"
#include "prx/libSceIcu/DataMemoryOwnership.hpp"
#include "prx/libSceIcu/tests/RecoveredSignatureChecks.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cmemory.h>
#include <cstring>
#include <thread>
#include <type_traits>
#include <udatamem.h>
#include <vector>

#include <sys/mman.h>
#include <unistd.h>

namespace UdataClose {

using IcuRecoveredTest::Require;

static_assert(std::is_same_v<decltype(&udata_close_nid_postfix), void (APS5_VABI*)(UDataMemory*)>);
static_assert(sizeof(UDataMemory) == 56);
static_assert(alignof(UDataMemory) == 8);
static_assert(offsetof(UDataMemory, vFuncs) == 0);
static_assert(offsetof(UDataMemory, pHeader) == 8);
static_assert(offsetof(UDataMemory, toc) == 16);
static_assert(offsetof(UDataMemory, heapAllocated) == 24);
static_assert(offsetof(UDataMemory, mapAddr) == 32);
static_assert(offsetof(UDataMemory, map) == 40);
static_assert(offsetof(UDataMemory, length) == 48);

namespace {

#if defined(__APPLE__)
using MincoreVector = char;  // macOS declares mincore with char *, Linux with unsigned char *
#else
using MincoreVector = unsigned char;
#endif

// The mapping udata_close must unmap. Under Rosetta a process sees 4 KiB pages on a 16 KiB-page
// kernel: unmapping 4 KiB of a 16 KiB page leaves the kernel page mapped, so mincore still finds
// it. A whole kernel page is mapped there, so the unmap reaches the kernel.
std::size_t MappingBytes() {
    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
#if defined(__APPLE__)
    return pageSize < 16384 ? 16384 : pageSize;
#else
    return pageSize;
#endif
}

struct GuardedData {
    std::array<std::uint8_t, 32> before;
    UDataMemory data;
    std::array<std::uint8_t, 32> after;
};

void RequireGuards(const GuardedData& guarded) {
    for (auto value : guarded.before) Require(value == 0xa5);
    for (auto value : guarded.after) Require(value == 0x5a);
}

bool Mapped(void* mapping, std::size_t bytes) {
    errno = 0;
#if defined(__APPLE__)
    if (msync(mapping, bytes, MS_ASYNC) == 0) return true;
#else
    unsigned char residency = 0;
    if (mincore(mapping, bytes, &residency) == 0) return true;
#endif
    Require(errno == ENOMEM);
    return false;
}

void RequireInitialized(const UDataMemory& data) {
    UDataMemory expected{};
    expected.length = -1;
    Require(std::memcmp(&data, &expected, sizeof(data)) == 0);
}

void ThrowUnreadable() {
    const std::uint64_t unreadable = 0x1;
    IcuRecoveredTest::RequireThrows([&] { udata_close_nid_postfix(reinterpret_cast<UDataMemory*>(unreadable)); });
    errno = 0x7f;
    IcuRecoveredTest::RequireThrows([&] { udata_close_nid_postfix(reinterpret_cast<UDataMemory*>(~0ull)); });
    Require(errno == 0x7f);
    IcuRecoveredTest::RequireThrows([&] { udata_close_nid_postfix(reinterpret_cast<UDataMemory*>(0x1ull)); });
    Require(errno == 0x7f);
}

void Null() {
    errno = EDOM;
    udata_close_nid_postfix(nullptr);
    Require(errno == EDOM);
}

void Stack() {
    GuardedData guarded{};
    guarded.before.fill(0xa5);
    guarded.after.fill(0x5a);
    std::memset(&guarded.data, 0, sizeof(guarded.data));
    udata_close_nid_postfix(&guarded.data);
    RequireInitialized(guarded.data);
    RequireGuards(guarded);

    udata_close_nid_postfix(&guarded.data);
    RequireInitialized(guarded.data);
    RequireGuards(guarded);
}

void Parity() {
    UDataMemory expected{};
    UDataMemory actual{};
    expected.vFuncs = reinterpret_cast<const commonDataFuncs*>(static_cast<std::uintptr_t>(0x10));
    expected.pHeader = reinterpret_cast<const DataHeader*>(static_cast<std::uintptr_t>(0x20));
    expected.toc = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(0x30));
    expected.length = 71;
    actual = expected;
    udata_close(&expected);
    udata_close_nid_postfix(&actual);
    Require(std::memcmp(&actual, &expected, sizeof(actual)) == 0);
}

void Mapping() {
    const auto pageSize = MappingBytes();
    void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);

    GuardedData guarded{};
    guarded.before.fill(0xa5);
    guarded.after.fill(0x5a);
    guarded.data.pHeader = static_cast<const DataHeader*>(mapping);
    guarded.data.mapAddr = mapping;
    guarded.data.map = static_cast<char*>(mapping) + pageSize;
    guarded.data.length = static_cast<std::int32_t>(pageSize);
    udata_close_nid_postfix(&guarded.data);

    Require(Mapped(mapping, pageSize));
    RequireInitialized(guarded.data);
    RequireGuards(guarded);
    Require(munmap(mapping, pageSize) == 0);
}

void ReadOnlyWriteback() {
    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);
    auto* data = static_cast<UDataMemory*>(mapping);
    std::memset(data, 0, sizeof(*data));
    data->length = 42;
    Require(mprotect(mapping, pageSize, PROT_READ) == 0);
    IcuRecoveredTest::RequireThrows([&] { udata_close_nid_postfix(data); });
    UDataMemory after{};
    std::memcpy(&after, data, sizeof(after));
    Require(after.length == 42);
    Require(after.heapAllocated == 0);
    Require(munmap(mapping, pageSize) == 0);
}

void TrustedClosePreservesErrno() {
    errno = 0;
    UErrorCode status = U_ZERO_ERROR;
    UDataMemory* data = UDataMemory_createNewInstance(&status);
    Require(status == U_ZERO_ERROR);
    Require(data != nullptr);
    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);
    IcuDataMemoryOwnership::Register(data, mapping, mapping, static_cast<char*>(mapping) + pageSize);
    data->pHeader = static_cast<const DataHeader*>(mapping);
    data->mapAddr = mapping;
    data->map = static_cast<char*>(mapping) + pageSize;
    errno = 0x41;
    udata_close_nid_postfix(data);
    Require(errno == 0x41);
    Require(!IcuDataMemoryOwnership::IsRegistered(data));
    Require(!Mapped(mapping, pageSize));
}

void ReusedAddressLifecycle() {
    UErrorCode status = U_ZERO_ERROR;
    UDataMemory* first = UDataMemory_createNewInstance(&status);
    Require(status == U_ZERO_ERROR);
    Require(first != nullptr);
    IcuDataMemoryOwnership::Register(first, nullptr, nullptr, nullptr);
    udata_close_nid_postfix(first);
    Require(!IcuDataMemoryOwnership::IsRegistered(first));

    UDataMemory* unregistered = UDataMemory_createNewInstance(&status);
    Require(status == U_ZERO_ERROR);
    Require(unregistered != nullptr);
    unregistered->length = 99;
    udata_close_nid_postfix(unregistered);
    RequireInitialized(*unregistered);
    uprv_free(unregistered);

    UDataMemory* reregistered = UDataMemory_createNewInstance(&status);
    Require(status == U_ZERO_ERROR);
    Require(reregistered != nullptr);
    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);
    IcuDataMemoryOwnership::Register(reregistered, mapping, mapping, static_cast<char*>(mapping) + pageSize);
    udata_close_nid_postfix(reregistered);
    Require(!Mapped(mapping, pageSize));
}

void Heap() {
    UErrorCode status = U_ZERO_ERROR;
    UDataMemory* data = UDataMemory_createNewInstance(&status);
    Require(status == U_ZERO_ERROR);
    Require(data != nullptr);
    Require(data->heapAllocated);
    const auto pageSize = MappingBytes();
    void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);
    IcuDataMemoryOwnership::Register(data, mapping, mapping, static_cast<char*>(mapping) + pageSize);
    data->pHeader = static_cast<const DataHeader*>(mapping);
    data->mapAddr = mapping;
    data->map = static_cast<char*>(mapping) + pageSize;
    data->length = static_cast<std::int32_t>(pageSize);
    data->pHeader = static_cast<const DataHeader*>(nullptr);
    data->mapAddr = reinterpret_cast<void*>(static_cast<std::uintptr_t>(0x1));
    data->map = static_cast<char*>(nullptr);
    data->length = 12345;
    udata_close_nid_postfix(data);

    Require(!Mapped(mapping, pageSize));
}

void ForgedOwnershipFlag() {
    GuardedData guarded{};
    guarded.before.fill(0xa5);
    guarded.after.fill(0x5a);
    std::memset(&guarded.data, 0, sizeof(guarded.data));
    guarded.data.heapAllocated = 1;
    guarded.data.length = 42;
    udata_close_nid_postfix(&guarded.data);
    RequireInitialized(guarded.data);
    RequireGuards(guarded);
}

void UnregisteredGarbage() {
    GuardedData guarded{};
    guarded.before.fill(0xa5);
    guarded.after.fill(0x5a);
    std::memset(&guarded.data, 0, sizeof(guarded.data));
    guarded.data.heapAllocated = 1;
    guarded.data.length = 101;
    udata_close_nid_postfix(&guarded.data);
    RequireInitialized(guarded.data);
    RequireGuards(guarded);
}

void ForgedMapping() {
    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
    void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapping != MAP_FAILED);

    GuardedData guarded{};
    guarded.before.fill(0xa5);
    guarded.after.fill(0x5a);
    std::memset(&guarded.data, 0, sizeof(guarded.data));
    guarded.data.pHeader = static_cast<const DataHeader*>(mapping);
    guarded.data.mapAddr = mapping;
    guarded.data.map = static_cast<char*>(mapping) + pageSize;
    guarded.data.length = static_cast<std::int32_t>(pageSize);

    udata_close_nid_postfix(&guarded.data);

    Require(Mapped(mapping, pageSize));
    RequireInitialized(guarded.data);
    RequireGuards(guarded);
    Require(munmap(mapping, pageSize) == 0);
}

void ConcurrentLifecycle() {
    std::vector<std::thread> workers;
    workers.reserve(4);
    for (int worker = 0; worker < 4; ++worker) {
        workers.emplace_back([] {
            for (int iteration = 0; iteration < 250; ++iteration) {
                UErrorCode status = U_ZERO_ERROR;
                UDataMemory* data = UDataMemory_createNewInstance(&status);
                Require(status == U_ZERO_ERROR);
                Require(data != nullptr);
                if (iteration % 25 == 0) {
                    const auto pageSize = static_cast<std::size_t>(sysconf(_SC_PAGESIZE));
                    void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    Require(mapping != MAP_FAILED);
                    IcuDataMemoryOwnership::Register(data, mapping, mapping, static_cast<char*>(mapping) + pageSize);
                } else {
                    IcuDataMemoryOwnership::Register(data, nullptr, nullptr, nullptr);
                }
                errno = 0x33;
                udata_close_nid_postfix(data);
                Require(errno == 0x33);
            }
        });
    }
    for (auto& worker : workers) worker.join();
}

void Run() {
    Null();
    ThrowUnreadable();
    TrustedClosePreservesErrno();
    ReusedAddressLifecycle();
    ConcurrentLifecycle();
    Stack();
    Parity();
    Mapping();
    ReadOnlyWriteback();
    Heap();
    ForgedOwnershipFlag();
    ForgedMapping();
    UnregisteredGarbage();
}

}

}

void CheckIcuDataMemory() {
    UdataClose::Run();
}
