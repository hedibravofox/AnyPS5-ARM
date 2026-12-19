#include "prx/libkernel/Time/include/Time.hpp"
#include "SceTypes.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>


using Clock = std::chrono::steady_clock;

static constexpr KernelUseconds SHORT_MICROS = 20;
static constexpr unsigned LOOP_SLEEPS = 2000;

static void Require(bool value) {
    if (!value) std::abort();
}

static std::chrono::nanoseconds Usleep(KernelUseconds microseconds) {
    const auto start = Clock::now();
    Require(sceKernelUsleep_nid_postfix(microseconds) == 0);
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
}

static void EveryShortSleepTakesTheRequest() {
    for (const KernelUseconds microseconds : {1u, 5u, 20u, 49u}) {
        for (unsigned i = 0; i < 200; ++i) Require(Usleep(microseconds) >= std::chrono::microseconds(microseconds));
    }
}

static void ShortNanosleepTakesTheRequest() {
    const KernelTimespec request{0, 20000};
    for (unsigned i = 0; i < 200; ++i) {
        const auto start = Clock::now();
        Require(sceKernelNanosleep(&request, nullptr) == 0);
        Require(Clock::now() - start >= std::chrono::nanoseconds(20000));
    }
}

static void LoopOfShortSleepsTakesEveryRequest() {
    const auto start = Clock::now();
    for (unsigned i = 0; i < LOOP_SLEEPS; ++i) Require(sceKernelUsleep_nid_postfix(SHORT_MICROS) == 0);
    Require(Clock::now() - start >= std::chrono::microseconds(SHORT_MICROS) * LOOP_SLEEPS);
}


int main() {
    EveryShortSleepTakesTheRequest();
    ShortNanosleepTakesTheRequest();
    LoopOfShortSleepsTakesEveryRequest();
    return 0;
}
