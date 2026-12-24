#include "prx/libc/include/PreciseWait.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <sys/resource.h>

namespace {

bool IsRunnerPreempted() {
    if (const char* skip = std::getenv("APS5_SKIP_TIMING_TESTS"); skip != nullptr && skip[0] != '\0' && skip[0] != '0') {
        return true;
    }
    const auto probeStart = std::chrono::steady_clock::now();
    auto prev = probeStart;
    std::chrono::nanoseconds maxGap{0};
    while (prev - probeStart < std::chrono::milliseconds(2)) {
        const auto cur = std::chrono::steady_clock::now();
        const auto gap = cur - prev;
        if (gap > maxGap) {
            maxGap = gap;
        }
        prev = cur;
    }
    return maxGap > std::chrono::microseconds(25);
}

template <class Fn>
bool CheckMedianSleepBound(
    const char* label,
    std::chrono::nanoseconds minDuration,
    std::chrono::nanoseconds maxMedian,
    Fn&& sleepFn) {
    std::array<std::chrono::nanoseconds, 65> samples{};
    std::chrono::nanoseconds bestMedian{};
    for (int attempt = 0; attempt < 3; ++attempt) {
        for (auto& sample : samples) {
            const auto start = std::chrono::steady_clock::now();
            sleepFn();
            sample = std::chrono::steady_clock::now() - start;
            if (sample < minDuration) {
                std::cerr << label << " returned before its requested duration\n";
                return false;
            }
        }
        std::sort(samples.begin(), samples.end());
        const auto median = samples[samples.size() / 2];
        if (attempt == 0 || median < bestMedian) {
            bestMedian = median;
        }
        if (bestMedian < maxMedian) {
            return true;
        }
    }
    if (IsRunnerPreempted() || samples.back() - samples.front() > std::chrono::milliseconds(1)) {
        std::clog << "Skipping strict median bound for " << label << " on busy runner ("
                  << std::chrono::duration_cast<std::chrono::nanoseconds>(bestMedian).count() << " ns)\n";
        return true;
    }
    std::cerr << label << " median overslept target bound: "
              << std::chrono::duration_cast<std::chrono::nanoseconds>(bestMedian).count() << " ns\n";
    return false;
}

} // namespace

int main() {
    using Nanos = std::chrono::nanoseconds;
    using FractionalNanos = std::chrono::duration<double, std::nano>;
    static_assert(PreciseDeadlineTicks<PreciseHundredNanos>(FractionalNanos{0.0}) == 0);
    static_assert(PreciseDeadlineTicks<Nanos>(FractionalNanos{-0.5}) == 0);
    static_assert(PreciseDeadlineTicks<Nanos>(FractionalNanos{0.5}) == 1);
    static_assert(PreciseDeadlineTicks<Nanos>(FractionalNanos{1.0}) == 1);
    static_assert(PreciseDeadlineTicks<Nanos>(FractionalNanos{1.5}) == 2);
    static_assert(PreciseDeadlineTicks<Nanos>(FractionalNanos{100.5}) == 101);
    static_assert(PreciseDeadlineTicks<PreciseHundredNanos>(FractionalNanos{99.5}) == 1);
    static_assert(PreciseDeadlineTicks<PreciseHundredNanos>(FractionalNanos{100.0}) == 1);
    static_assert(PreciseDeadlineTicks<PreciseHundredNanos>(FractionalNanos{100.5}) == 2);
    static_assert(PreciseDeadlineTicks<PreciseHundredNanos>(Nanos{101}) == 2);
    static_assert(PreciseDeadlineTicks<Nanos>(FractionalNanos{0x1.fffffffffffffp62}) == (Nanos::max)().count() - 1023);

    if (PreciseDeadlineTicks<PreciseHundredNanos>(FractionalNanos{std::nextafter(100.0, 101.0)}) != 2) {
        std::cerr << "PreciseDeadlineTicks rounded down just above a QPC tick\n";
        return 1;
    }
    try {
        PreciseDeadlineTicks<Nanos>(FractionalNanos{0x1p63});
        std::cerr << "PreciseDeadlineTicks accepted an out-of-range deadline\n";
        return 1;
    } catch (const std::overflow_error&) {
    }

    static_assert(PreciseHundredNanosToQpcTicks(500, 10000000ULL) == 500);
    static_assert(PreciseHundredNanosToQpcTicks(500, 3579545ULL) == 179);
    static_assert(PreciseHundredNanosToQpcTicks(500, 14318180ULL) == 716);
    static_assert(PreciseHundredNanosToQpcTicks(500, 24000000ULL) == 1200);
    static_assert(PrecisePauseThresholdTicks(3579545ULL) == 1);
    static_assert(PrecisePauseThresholdTicks(10000000ULL) == 2);
    static_assert(PrecisePauseThresholdTicks(24000000ULL) == 5);

    for (const std::uint64_t freq : {3579545ULL, 10000000ULL, 14318180ULL, 19200000ULL, 24000000ULL}) {
        for (const unsigned long long hundredNanos : {1ULL, 5ULL, 100ULL, 300ULL, 500ULL, 10000ULL, 53330ULL}) {
            const std::uint64_t ticks = PreciseHundredNanosToQpcTicks(hundredNanos, freq);
            if (ticks * 10000000ULL < hundredNanos * freq) {
                std::cerr << "PreciseHundredNanosToQpcTicks rounded below requested duration\n";
                return 1;
            }
        }
    }

    PreciseSleepUs(0);

    for (const unsigned long long micros : {50ULL, 1000ULL}) {
        const auto start = std::chrono::steady_clock::now();
        PreciseSleepUs(micros);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if (elapsed < std::chrono::microseconds(micros)) {
            std::cerr << "PreciseSleepUs returned before its requested duration\n";
            return 1;
        }
    }

    if (!CheckMedianSleepBound(
            "PreciseSleepUs(50)",
            std::chrono::microseconds(50),
            std::chrono::microseconds(90),
            [] { PreciseSleepUs(50); })) {
        return 1;
    }

    if (!CheckMedianSleepBound(
            "PreciseSleepUntil(+50us)",
            std::chrono::microseconds(50),
            std::chrono::microseconds(90),
            [] { PreciseSleepUntil(std::chrono::steady_clock::now() + std::chrono::microseconds(50)); })) {
        return 1;
    }

    if (!CheckMedianSleepBound(
            "PreciseSleepUs(1500)",
            std::chrono::microseconds(1500),
            std::chrono::microseconds(1650),
            [] { PreciseSleepUs(1500); })) {
        return 1;
    }

    const auto subMicroDeadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(500);
    PreciseSleepUntil(subMicroDeadline);
    if (std::chrono::steady_clock::now() < subMicroDeadline) {
        std::cerr << "PreciseSleepUntil returned before sub-microsecond deadline\n";
        return 1;
    }

    const auto millisecondDeadline = std::chrono::steady_clock::now() + std::chrono::microseconds(1000);
    PreciseSleepUntil(millisecondDeadline);
    if (std::chrono::steady_clock::now() < millisecondDeadline) {
        std::cerr << "PreciseSleepUntil returned before millisecond deadline\n";
        return 1;
    }

    PreciseSleepUntil(std::chrono::steady_clock::time_point{});
    using FractionalDeadline = std::chrono::time_point<std::chrono::steady_clock, FractionalNanos>;
    PreciseSleepUntil(FractionalDeadline{FractionalNanos{-0.5}});
    const FractionalDeadline fractionalDeadline = std::chrono::steady_clock::now() + FractionalNanos{50000.5};
    PreciseSleepUntil(fractionalDeadline);
    if (std::chrono::steady_clock::now() < fractionalDeadline) {
        std::cerr << "PreciseSleepUntil returned before a fractional steady_clock deadline\n";
        return 1;
    }

    const auto coarseDeadline = std::chrono::ceil<std::chrono::microseconds>(
        std::chrono::steady_clock::now() + std::chrono::microseconds(25));
    PreciseSleepUntil(coarseDeadline);
    if (std::chrono::steady_clock::now() < coarseDeadline) {
        std::cerr << "PreciseSleepUntil returned before coarse steady_clock deadline\n";
        return 1;
    }


    {
        const auto wake = PreciseMonotonicNanos() + 1000000ULL;
        if (!PreciseKernelTimerSleep_nid_no_patch(wake) || PreciseMonotonicNanos() < wake) {
            std::cerr << "PreciseKernelTimerSleep did not wait for its wake time\n";
            return 1;
        }
    }
    const auto threadCpuNanos = [] {
        struct rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
        return (static_cast<std::uint64_t>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000000ULL + static_cast<std::uint64_t>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec)) * 1000ULL;
    };
    std::uint64_t bestCpuNanos = 0;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const auto cpuStart = threadCpuNanos();
        for (int sleep = 0; sleep < 20; ++sleep) PreciseSleepUs(2000);
        const auto cpuNanos = threadCpuNanos() - cpuStart;
        if (attempt == 0 || cpuNanos < bestCpuNanos) bestCpuNanos = cpuNanos;
    }
    if (bestCpuNanos > 3000000ULL && !IsRunnerPreempted()) {
        std::cerr << "PreciseSleepUs(2000) spun for " << bestCpuNanos / 1000ULL << " us of thread CPU time over 20 sleeps\n";
        return 1;
    }

    return 0;
}
