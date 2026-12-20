#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Texture.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>

#if defined(__linux__) || defined(__APPLE__)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr int Skipped = 77;

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

#if defined(__linux__) || defined(__APPLE__)
constexpr std::size_t Pages = 64;

std::atomic<unsigned> resolves{0};

void ResolveUnderTheGpuMutex(std::uintptr_t, std::uintptr_t) {
    const std::lock_guard lock(AgcDriver::GuestMemory::GpuMutex());
    resolves.fetch_add(1, std::memory_order_acq_rel);
}

int HelperReadsTrappedPagesForTheGpuMutexHolder() {
    if (!GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix() || !GuestWriteWatch::GuestWriteWatchSetReadTrapResolver_nid_postfix(&ResolveUnderTheGpuMutex)) {
        std::cout << "skipped, the host write watch cannot set read traps\n";
        return Skipped;
    }
    GuestWriteWatch::GuestWriteWatchSetReadTrapBypass_nid_postfix(&AgcDriver::Graphics::LabelTrapBypassed);
    const auto page = static_cast<std::size_t>(::getpagesize());
    const auto bytes = Pages * page;
    void* mapped = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(mapped != MAP_FAILED, "cannot map the test range");
    auto* base = static_cast<std::uint8_t*>(mapped);
    std::uint64_t expected = 0;
    for (std::size_t index = 0; index < Pages; ++index) {
        base[index * page] = static_cast<std::uint8_t>(index + 1);
        expected += index + 1;
    }
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(base, bytes);
    const auto begin = reinterpret_cast<std::uintptr_t>(base);
    Require(GuestWriteWatch::GuestWriteWatchCovers_nid_postfix(begin, bytes), "the test range is not watched");
    for (std::size_t index = 0; index < Pages; ++index) Require(GuestWriteWatch::GuestWriteWatchTrapReads_nid_postfix(begin + index * page, page), "a page of the test range was not trapped");
    Require(!AgcDriver::GuestMemory::ServesGpuHolder(), "a thread that serves nobody is taken for a helper of the GPU mutex holder");
    std::atomic<bool> finished{false};
    std::atomic<bool> servedInside{false};
    std::atomic<bool> servedAfter{true};
    std::uint64_t sum = 0;
    std::thread holder([&] {
        const std::lock_guard lock(AgcDriver::GuestMemory::GpuMutex());
        std::thread helper([&] {
            {
                const AgcDriver::GuestMemory::GpuHolderService service(true);
                servedInside.store(AgcDriver::GuestMemory::ServesGpuHolder(), std::memory_order_release);
                for (std::size_t index = 0; index < Pages; ++index) sum += static_cast<volatile std::uint8_t*>(base)[index * page];
            }
            servedAfter.store(AgcDriver::GuestMemory::ServesGpuHolder(), std::memory_order_release);
        });
        helper.join();
        finished.store(true, std::memory_order_release);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!finished.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (!finished.load(std::memory_order_acquire)) {
        std::cerr << "a helper the GPU mutex holder waits for did not finish reading read-trapped pages within 20 s\n";
        std::_Exit(1);
    }
    holder.join();
    for (std::size_t index = 0; index < Pages; ++index) GuestWriteWatch::GuestWriteWatchReleaseReads_nid_postfix(begin + index * page, page);
    GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(base, bytes);
    ::munmap(base, bytes);
    Require(servedInside.load(std::memory_order_acquire), "the helper did not count as serving the GPU mutex holder inside its service");
    Require(!servedAfter.load(std::memory_order_acquire), "the helper still counted as serving the GPU mutex holder after its service ended");
    Require(sum == expected, "the helper read wrong bytes through the read-trapped pages");
    Require(resolves.load(std::memory_order_acquire) == 0u, "a page the helper read for the GPU mutex holder was resolved instead of read through the bypass");
    std::cout << "GPU holder service read trap test passed\n";
    return 0;
}
#endif

}

int main() {
    try {
#if defined(__linux__) || defined(__APPLE__)
        return HelperReadsTrappedPagesForTheGpuMutexHolder();
#else
        std::cout << "skipped, the read trap resolver this test drives exists on Linux and macOS\n";
        return Skipped;
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
