#include "prx/libc/include/HostThreadSlot.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>

static void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "HostThreadSlot check failed at line %d\n", line);
        std::abort();
    }
}

#define Require(value) Check((value), __LINE__)

static void CheckHostThreadSlot() {
    struct PrimaryTag {};
    using PrimarySlot = HostThreadSlot<std::uintptr_t, PrimaryTag>;
    constexpr std::uintptr_t mainValue = static_cast<std::uintptr_t>(0x1122334455667788ULL);
    Require(PrimarySlot::Get() == 0);
    PrimarySlot::Set(mainValue);
    Require(PrimarySlot::Get() == mainValue);

    struct SubWordValue {
        std::uint16_t head;
        std::uint8_t tail;
    };
    struct SubWordTag {};
    using SubWordSlot = HostThreadSlot<SubWordValue, SubWordTag>;
    const auto initialSubWord = SubWordSlot::Get();
    Require(initialSubWord.head == 0 && initialSubWord.tail == 0);
    SubWordSlot::Set(SubWordValue{0x4a7bu, 0xc9u});
    const auto roundTripSubWord = SubWordSlot::Get();
    Require(roundTripSubWord.head == 0x4a7bu && roundTripSubWord.tail == 0xc9u);

    struct ByteTag {};
    using ByteSlot = HostThreadSlot<std::uint8_t, ByteTag>;
    Require(ByteSlot::Get() == 0);
    ByteSlot::Set(0x5au);
    Require(ByteSlot::Get() == 0x5au);

    std::uintptr_t workerInitial = 1;
    std::uintptr_t workerObserved = 0;
    std::uint8_t workerByteInitial = 1;
    std::uint8_t workerByteObserved = 0;
    std::thread worker([&] {
        workerInitial = PrimarySlot::Get();
        PrimarySlot::Set(static_cast<std::uintptr_t>(0x99aabbccddeeff00ULL));
        workerObserved = PrimarySlot::Get();
        workerByteInitial = ByteSlot::Get();
        ByteSlot::Set(0x3cu);
        workerByteObserved = ByteSlot::Get();
    });
    worker.join();
    Require(workerInitial == 0);
    Require(workerObserved == static_cast<std::uintptr_t>(0x99aabbccddeeff00ULL));
    Require(workerByteInitial == 0);
    Require(workerByteObserved == 0x3cu);
    Require(PrimarySlot::Get() == mainValue);
    Require(ByteSlot::Get() == 0x5au);

}

int main() {
    CheckHostThreadSlot();
}
