#include "prx/libSceAgcDriver/Graphics/include/MapImportGate.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>

namespace {

namespace Gate = AgcDriver::Graphics::MapImportGate;

constexpr std::uint64_t Address = 0x200000000ull;
constexpr std::uint64_t Bytes = 0x10000;
constexpr std::uint32_t Yields = 16;
constexpr std::array<std::uint32_t, 7> SleepsUs{16, 32, 64, 128, 256, 512, 1024};

void Require(bool condition, const char* message) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", message);
    std::fflush(stderr);
    std::_Exit(1);
}

void RequireStep(std::uint32_t round, std::uint32_t expected) {
    const auto step = Gate::BackoffStep(round).count();
    if (step == expected) return;
    std::fprintf(stderr, "backoff round %u: %lld us, expected %u us\n", round, static_cast<long long>(step), expected);
    Require(false, "the map-time import's backoff changed its steps");
}

void CheckSteps() {
    for (std::uint32_t round = 0; round < Yields; ++round) RequireStep(round, 0);
    for (std::uint32_t index = 0; index < SleepsUs.size(); ++index) RequireStep(Yields + index, SleepsUs[index]);
    for (std::uint32_t round = Yields + SleepsUs.size(); round < 4096; ++round) RequireStep(round, SleepsUs.back());
    RequireStep(std::numeric_limits<std::uint32_t>::max(), SleepsUs.back());
}

void CheckImportWaits() {
    std::atomic<bool> published{false};
    std::atomic<bool> release{false};
    std::atomic<bool> imported{false};
    const auto before = Gate::CountersForTest();

    std::thread publisher([&] {
        const Gate::PublishHold hold(Address, Bytes);
        published.store(true, std::memory_order_release);
        while (!release.load(std::memory_order_acquire)) std::this_thread::yield();
    });
    while (!published.load(std::memory_order_acquire)) std::this_thread::yield();
    std::thread importer([&] {
        const Gate::ImportHold hold(Gate::StripesOf(Address, Address + Bytes));
        imported.store(true, std::memory_order_release);
    });
    while (Gate::DrainingImportsForTest() == 0) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    Require(!imported.load(std::memory_order_acquire), "the map-time import did not wait for the open publication");
    release.store(true, std::memory_order_release);
    publisher.join();
    importer.join();
    const auto after = Gate::CountersForTest();

    Require(imported.load(std::memory_order_acquire), "the map-time import did not go through after the publication ended");
    Require(after.drainWaits == before.drainWaits + 1, "the map-time import did not drain the fast publication");
    Require(after.importHolds == before.importHolds + 1, "the map-time import did not take its stripes");
    Require(Gate::DrainingImportsForTest() == 0, "a map-time import is still draining");
}

}

int main() {
    CheckSteps();
    CheckImportWaits();
    std::puts("a map-time import waits for an open publication and retries at the expected backoff steps");
    return 0;
}
