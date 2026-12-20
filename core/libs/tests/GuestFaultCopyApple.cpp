#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libkernel/include/Api.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <vector>

static void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "guest fault copy check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

static void* const Unmapped = reinterpret_cast<void*>(0x10);

static unsigned char* MapPages(std::size_t count) {
    const auto page = static_cast<std::size_t>(getpagesize());
    auto* pages = static_cast<unsigned char*>(mmap(nullptr, page * count, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(pages != MAP_FAILED);
    return pages;
}

static void RequireEveryLengthAndAlignment() {
    for (std::size_t bytes = 0; bytes <= 300; ++bytes) {
        for (std::size_t from = 0; from < 16; ++from) {
            for (std::size_t to = 0; to < 16; ++to) {
                std::vector<unsigned char> source(bytes + from + 32), destination(bytes + to + 32, 0xcc);
                for (std::size_t index = 0; index < source.size(); ++index) source[index] = static_cast<unsigned char>(index * 7 + bytes);
                Require(GuestCopyIn_nid_no_patch(destination.data() + to, source.data() + from, bytes));
                Require(std::memcmp(destination.data() + to, source.data() + from, bytes) == 0);
                for (std::size_t index = 0; index < to; ++index) Require(destination[index] == 0xcc);
                for (std::size_t index = to + bytes; index < destination.size(); ++index) Require(destination[index] == 0xcc);
                std::fill(destination.begin(), destination.end(), 0xcc);
                Require(GuestCopyOut_nid_no_patch(destination.data() + to, source.data() + from, bytes));
                Require(std::memcmp(destination.data() + to, source.data() + from, bytes) == 0);
                for (std::size_t index = 0; index < to; ++index) Require(destination[index] == 0xcc);
                for (std::size_t index = to + bytes; index < destination.size(); ++index) Require(destination[index] == 0xcc);
            }
        }
    }
}

static void RequireFaultsReturnFalse() {
    const auto page = static_cast<std::size_t>(getpagesize());
    auto* pages = MapPages(4);
    std::memset(pages, 0x5a, page * 4);
    Require(mprotect(pages + page, page, PROT_NONE) == 0);
    Require(mprotect(pages + page * 2, page, PROT_READ) == 0);
    Require(mprotect(pages + page * 3, page, PROT_NONE) == 0);
    unsigned char buffer[512] = {};
    Require(GuestCopyIn_nid_no_patch(buffer, Unmapped, 0) && GuestCopyOut_nid_no_patch(Unmapped, buffer, 0));
    for (void* bad : {Unmapped, static_cast<void*>(pages + page), static_cast<void*>(pages + page * 3)}) {
        errno = 71;
        Require(!GuestCopyIn_nid_no_patch(buffer, bad, 64));
        Require(!GuestCopyOut_nid_no_patch(bad, buffer, 64));
        Require(errno == 71);
    }
    for (std::size_t bytes = 2; bytes <= 300; ++bytes) {
        for (std::size_t readable = 1; readable < bytes && readable <= 40; ++readable) {
            Require(!GuestCopyIn_nid_no_patch(buffer, pages + page - readable, bytes));
            Require(!GuestCopyOut_nid_no_patch(pages + page - readable, buffer, bytes));
            Require(!GuestCopyIn_nid_no_patch(buffer, pages + page * 3 - readable, bytes));
        }
    }
    std::memset(pages, 0x5a, page);
    for (std::size_t bytes = 1; bytes <= 300; ++bytes) {
        std::memset(buffer, 0xcc, sizeof(buffer));
        Require(GuestCopyIn_nid_no_patch(buffer, pages + page - bytes, bytes));
        for (std::size_t index = 0; index < bytes; ++index) Require(buffer[index] == 0x5a);
        Require(buffer[bytes] == 0xcc);
        Require(GuestCopyIn_nid_no_patch(buffer, pages + page * 3 - bytes, bytes));
        Require(GuestCopyOut_nid_no_patch(pages + page - bytes, buffer, bytes));
    }
    Require(GuestCopyIn_nid_no_patch(buffer, pages + page * 2, 64));
    Require(!GuestCopyOut_nid_no_patch(pages + page * 2, buffer, 64));
    Require(munmap(pages, page * 4) == 0);
}

static std::atomic<std::uint64_t> g_written{0};

static void NoteWritten(void*, std::uintptr_t begin, std::uintptr_t end) {
    g_written.fetch_add(end - begin, std::memory_order_relaxed);
}

static void RequireWatchedDestinationIsRecorded() {
    if (!GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix()) {
        std::puts("watched destination skipped: no write watch");
        return;
    }
    const auto page = static_cast<std::size_t>(getpagesize());
    auto* pages = MapPages(4);
    std::memset(pages, 0x11, page * 4);
    GuestWriteWatch::GuestWriteWatchRegister_nid_postfix(pages, page * 4);
    Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(reinterpret_cast<std::uintptr_t>(pages), page * 4, &NoteWritten, nullptr));
    g_written.store(0);
    unsigned char source[300];
    for (std::size_t index = 0; index < sizeof(source); ++index) source[index] = static_cast<unsigned char>(index + 3);
    Require(GuestCopyOut_nid_no_patch(pages + page * 2 - 150, source, sizeof(source)));
    Require(std::memcmp(pages + page * 2 - 150, source, sizeof(source)) == 0);
    Require(GuestWriteWatch::GuestWriteWatchCollect_nid_postfix(reinterpret_cast<std::uintptr_t>(pages), page * 4, &NoteWritten, nullptr));
    Require(g_written.load() >= page * 2);
    unsigned char back[300] = {};
    Require(GuestCopyIn_nid_no_patch(back, pages + page * 2 - 150, sizeof(back)));
    Require(std::memcmp(back, source, sizeof(source)) == 0);
    Require(GuestWriteWatch::GuestWriteWatchUnregister_nid_postfix(pages, page * 4));
    Require(munmap(pages, page * 4) == 0);
}

static void RequireThreadsBesideMapping() {
    const auto page = static_cast<std::size_t>(getpagesize());
    auto* window = MapPages(8);
    std::atomic<bool> stop{false};
    std::atomic<int> failures{0};
    std::atomic<std::uint64_t> refused{0};
    std::thread mapper([&] {
        while (!stop.load(std::memory_order_relaxed)) {
            for (std::size_t index = 0; index < 8; index += 2) {
                if (mprotect(window + page * index, page, PROT_NONE) != 0) ++failures;
            }
            for (std::size_t index = 0; index < 8; index += 2) {
                if (mprotect(window + page * index, page, PROT_READ | PROT_WRITE) != 0) ++failures;
            }
        }
    });
    std::vector<std::thread> threads;
    for (int thread = 0; thread < 4; ++thread) {
        threads.emplace_back([&, thread] {
            unsigned char buffer[300];
            std::uint64_t source = 0x1122334455667788ull + static_cast<std::uint64_t>(thread);
            std::uint64_t destination = 0;
            for (int index = 0; index < 20000; ++index) {
                if (!GuestCopyIn_nid_no_patch(&destination, &source, sizeof(source)) || destination != source) ++failures;
                if (GuestCopyIn_nid_no_patch(&destination, Unmapped, sizeof(destination))) ++failures;
                const auto at = static_cast<std::size_t>(index % 7) * page + static_cast<std::size_t>(index % 97);
                if (!GuestCopyIn_nid_no_patch(buffer, window + at, sizeof(buffer))) refused.fetch_add(1, std::memory_order_relaxed);
                if (!GuestCopyIn_nid_no_patch(buffer, window + page + static_cast<std::size_t>(index % 97), sizeof(buffer))) ++failures;
            }
        });
    }
    for (auto& thread : threads) thread.join();
    stop.store(true);
    mapper.join();
    Require(failures.load() == 0);
    std::printf("copies refused beside the protection changes: %llu\n", static_cast<unsigned long long>(refused.load()));
    Require(munmap(window, page * 8) == 0);
}

static void PrintTimings() {
    const auto page = static_cast<std::size_t>(getpagesize());
    auto* pages = MapPages(2);
    std::memset(pages, 0x33, page * 2);
    std::vector<unsigned char> buffer(4096);
    for (const std::size_t bytes : {std::size_t{64}, std::size_t{4096}}) {
        constexpr int Rounds = 200000;
        auto start = std::chrono::steady_clock::now();
        for (int round = 0; round < Rounds; ++round) Require(GuestCopyInUnsynced_nid_no_patch(buffer.data(), pages + 8, bytes));
        const auto in = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / Rounds;
        start = std::chrono::steady_clock::now();
        for (int round = 0; round < Rounds; ++round) Require(GuestCopyOut_nid_no_patch(pages + 8, buffer.data(), bytes));
        const auto out = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / Rounds;
        std::printf("guest copy of %zu bytes: in %.0f ns, out %.0f ns (%s)\n", bytes, in, out, std::getenv("APS5_GUEST_COPY_SYSCALL") != nullptr ? "kernel call" : "in process");
    }
    Require(munmap(pages, page * 2) == 0);
}

int main() {
    RequireEveryLengthAndAlignment();
    RequireFaultsReturnFalse();
    RequireWatchedDestinationIsRecorded();
    RequireThreadsBesideMapping();
    PrintTimings();
    std::puts("guest fault copy tests passed");
    return 0;
}
