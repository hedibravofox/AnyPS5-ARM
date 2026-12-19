#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include "prx/libkernel/Pthread/include/Cond.hpp"
#include "prx/libkernel/Pthread/include/Mutex.hpp"
#include "prx/libkernel/Time/include/Time.hpp"
#include "SceTypes.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>


static void Require(bool value) {
    if (!value) std::abort();
}


constexpr int WAIT_ITERATIONS = 500;
constexpr int SHORT_WAIT_ITERATIONS = 1000;
constexpr std::uint64_t P99_WAIT_MAX_NANOS = 10000000ULL;

template<std::size_t N>
static bool LatencyWithinBounds(std::array<std::uint64_t, N> samples, std::uint64_t requestedNanos, const char* name) {
    std::sort(samples.begin(), samples.end());
    constexpr std::size_t p99Index = (N * 99 + 99) / 100 - 1;
    const bool within = samples[p99Index] < P99_WAIT_MAX_NANOS;
    std::cout << name << ": P99 overshoot " << (samples[p99Index] - requestedNanos) / 1000
              << " us (limit < " << (P99_WAIT_MAX_NANOS - requestedNanos) / 1000
              << " us), max overshoot " << (samples.back() - requestedNanos) / 1000 << " us" << (within ? "" : " EXCEEDED") << std::endl;
    return within;
}


static bool TestUsleep500us() {
    std::array<std::uint64_t, WAIT_ITERATIONS> samples{};
    const auto wallStart = std::chrono::steady_clock::now();

    for (int i = 0; i < WAIT_ITERATIONS; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        Require(sceKernelUsleep_nid_postfix(500) == 0);
        const auto t1 = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0);
        samples[i] = static_cast<std::uint64_t>(elapsed.count());
        Require(elapsed >= std::chrono::microseconds(500));
    }

    const auto wallEnd = std::chrono::steady_clock::now();
    return LatencyWithinBounds(samples, 500000ULL, "sceKernelUsleep(500 us)");
}

static bool TestUsleep100us() {
    std::array<std::uint64_t, SHORT_WAIT_ITERATIONS> samples{};
    const auto wallStart = std::chrono::steady_clock::now();

    for (int i = 0; i < SHORT_WAIT_ITERATIONS; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        Require(sceKernelUsleep_nid_postfix(100) == 0);
        const auto t1 = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0);
        samples[i] = static_cast<std::uint64_t>(elapsed.count());
        Require(elapsed >= std::chrono::microseconds(100));
    }

    const auto wallEnd = std::chrono::steady_clock::now();
    return LatencyWithinBounds(samples, 100000ULL, "sceKernelUsleep(100 us)");
}

static bool TestCondTimedwait500us() {
    std::array<std::uint64_t, WAIT_ITERATIONS> samples{};
    PthreadMutex mutex = nullptr;
    PthreadCond cond = nullptr;
    Require(scePthreadMutexInit(&mutex, nullptr, nullptr) == 0);
    Require(scePthreadCondInit(&cond, nullptr, nullptr) == 0);
    Require(scePthreadMutexLock(&mutex) == 0);

    const auto wallStart = std::chrono::steady_clock::now();

    for (int i = 0; i < WAIT_ITERATIONS; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        const int result = scePthreadCondTimedwait(&cond, &mutex, 500);
        Require(result == SCE_KERNEL_ERROR_ETIMEDOUT);
        const auto t1 = std::chrono::steady_clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0);
        samples[i] = static_cast<std::uint64_t>(elapsed.count());
        Require(elapsed >= std::chrono::microseconds(500));
    }

    const auto wallEnd = std::chrono::steady_clock::now();

    Require(scePthreadMutexUnlock(&mutex) == 0);
    Require(scePthreadCondDestroy(&cond) == 0);
    Require(scePthreadMutexDestroy(&mutex) == 0);

    return LatencyWithinBounds(samples, 500000ULL, "scePthreadCondTimedwait(500 us)");
}

static void RequireWithinBoundsInOneOfAttempts(bool (*test)(), int attempts) {
    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (test()) return;
    }
    std::abort();
}

static bool TestKsemTimedwait500us() {
    std::array<std::uint64_t, WAIT_ITERATIONS> samples{};
    std::intptr_t id = -1;
    Require(ksem_init_nid_postfix(&id, 0) == 0);
    for (auto& sample : samples) {
        const auto start = std::chrono::steady_clock::now();
        KernelTimespec deadline{};
        Require(clock_gettime_nid_postfix(0, &deadline) == 0);
        deadline.tv_nsec += 500000;
        if (deadline.tv_nsec >= 1000000000) {
            ++deadline.tv_sec;
            deadline.tv_nsec -= 1000000000;
        }
        Require(ksem_timedwait_nid_postfix(id, &deadline) == -1 && *__error_nid_postfix() == 60);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        Require(elapsed >= std::chrono::microseconds(500));
        sample = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
    }
    Require(ksem_destroy_nid_postfix(id) == 0);
    return LatencyWithinBounds(samples, 500000ULL, "ksem_timedwait(500 us)");
}


int main() {
    constexpr int ATTEMPTS = 3;
    RequireWithinBoundsInOneOfAttempts(TestUsleep100us, ATTEMPTS);
    RequireWithinBoundsInOneOfAttempts(TestUsleep500us, ATTEMPTS);
    RequireWithinBoundsInOneOfAttempts(TestCondTimedwait500us, ATTEMPTS);
    RequireWithinBoundsInOneOfAttempts(TestKsemTimedwait500us, ATTEMPTS);
    return 0;
}
