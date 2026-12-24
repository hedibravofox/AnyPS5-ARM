#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_PRECISEWAIT_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_PRECISEWAIT_HPP

#include <atomic>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <thread>
#include <type_traits>

inline constexpr std::uint64_t PreciseHundredNanosToQpcTicks(unsigned long long hundredNanos, std::uint64_t freq) {
    if (freq == 10000000ULL) [[likely]] {
        return hundredNanos;
    }
    const std::uint64_t wholeSeconds = hundredNanos / 10000000ULL;
    const std::uint64_t remHundredNanos = hundredNanos % 10000000ULL;
    return wholeSeconds * freq + (remHundredNanos * freq + 9999999ULL) / 10000000ULL;
}

inline constexpr std::uint64_t PrecisePauseThresholdTicks(std::uint64_t freq) {
    return PreciseHundredNanosToQpcTicks(2ULL, freq);
}

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#endif

inline void PreciseSpinPause() {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    _mm_pause();
#elif defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#else
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

#include <cerrno>
#include <time.h>
inline std::uint64_t PreciseMonotonicNanos() {
    // macOS's CLOCK_MONOTONIC counts whole microseconds; std::chrono::steady_clock reads CLOCK_MONOTONIC_RAW in
    // nanoseconds. CLOCK_UPTIME_RAW stops while the Mac sleeps, so after a sleep it lags steady_clock and a
    // steady_clock deadline turned into a wait with it would sleep for the time the Mac slept.
    return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
}

extern "C" bool PreciseKernelTimerSleep_nid_no_patch(std::uint64_t wakeNanos);

inline void PreciseSleepFromNanosWithSlack(std::uint64_t startNanos, unsigned long long nanos, bool allowLowSlack) {
    if (nanos == 0) {
        return;
    }
    const std::uint64_t deadlineNanos = startNanos + nanos;
    (void)allowLowSlack;
    constexpr unsigned long long kKernelTimerTailNanos = 30000ULL;
    constexpr unsigned long long kSpinTailNanos = 100000ULL;
    constexpr unsigned long long kMaxWakeMarginNanos = 5000000ULL;
    const bool timed = nanos > kKernelTimerTailNanos && PreciseKernelTimerSleep_nid_no_patch(deadlineNanos - kKernelTimerTailNanos);
    if (!timed && nanos > kSpinTailNanos) [[unlikely]] {
        const unsigned long long beforeTail = nanos - kSpinTailNanos;
        const unsigned long long margin = beforeTail * 3ULL / 10ULL;
        const unsigned long long sleepNanos = beforeTail - (margin < kMaxWakeMarginNanos ? margin : kMaxWakeMarginNanos);
        struct timespec req;
        req.tv_sec = static_cast<time_t>(sleepNanos / 1000000000ULL);
        req.tv_nsec = static_cast<long>(sleepNanos % 1000000000ULL);
        while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        }
    }
    for (;;) {
        const std::uint64_t nowNanos = PreciseMonotonicNanos();
        if (nowNanos >= deadlineNanos) {
            break;
        }
        if (deadlineNanos - nowNanos > 200ULL) {
            PreciseSpinPause();
        }
    }
}

inline void PreciseSleepFromNanos(std::uint64_t startNanos, unsigned long long nanos) {
    PreciseSleepFromNanosWithSlack(startNanos, nanos, true);
}

inline void PreciseSleepNanos(unsigned long long nanos) {
    if (nanos == 0) {
        return;
    }
    PreciseSleepFromNanos(PreciseMonotonicNanos(), nanos);
}

inline constexpr unsigned long long kSubTickWaitUs = 2000;

inline void PreciseSleepUs(unsigned long long micros) {
    if (micros == 0) {
        return;
    }
    PreciseSleepNanos(micros * 1000ULL);
    return;
}

using PreciseHundredNanos = std::chrono::duration<std::int64_t, std::ratio<1, 10000000>>;

template <class TTick, class TDuration>
inline constexpr std::uint64_t PreciseDeadlineTicks(TDuration deadline) {
    if (!(deadline.count() > 0)) [[unlikely]] {
        return 0;
    }
    if constexpr (std::chrono::treat_as_floating_point_v<typename TDuration::rep>) {
        const auto nanos = std::chrono::duration<long double, std::nano>(deadline);
        constexpr auto nanosLimit = static_cast<long double>((std::chrono::nanoseconds::max)().count()) + 1.0L;
        if (nanosLimit - nanos.count() < 1.0L) [[unlikely]] {
            throw std::overflow_error("precise deadline is out of range");
        }
        if (nanos.count() == 0.0L) {
            return 1;
        }
        const auto roundedNanos = std::chrono::ceil<std::chrono::nanoseconds>(nanos);
        return static_cast<std::uint64_t>(std::chrono::ceil<TTick>(roundedNanos).count());
    } else if constexpr (std::is_same_v<typename TDuration::period, std::nano>) {
        constexpr auto nanosPerTick = std::ratio_divide<typename TTick::period, std::nano>::num;
        const auto nanos = static_cast<std::uint64_t>(deadline.count());
        return (nanos - 1) / nanosPerTick + 1;
    } else {
        return static_cast<std::uint64_t>(std::chrono::ceil<TTick>(deadline).count());
    }
}

template <class TClock, class TDuration>
inline void PreciseSleepUntil(const std::chrono::time_point<TClock, TDuration>& deadline) {
#if defined(_LIBCPP_VERSION) && defined(CLOCK_MONOTONIC_RAW)
    if constexpr (std::is_same_v<TClock, std::chrono::steady_clock>) {
        const auto targetNanos = PreciseDeadlineTicks<std::chrono::nanoseconds>(deadline.time_since_epoch());
        if (targetNanos == 0) [[unlikely]] {
            return;
        }
        const std::uint64_t startNanos = PreciseMonotonicNanos();
        if (startNanos < targetNanos) {
            PreciseSleepFromNanos(startNanos, targetNanos - startNanos);
        }
        return;
    }
#endif
    const std::uint64_t startNanos = PreciseMonotonicNanos();
    const auto now = TClock::now();
    if (now < deadline) {
        const auto remainingNs = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now).count();
        if (remainingNs > 0) {
            PreciseSleepFromNanos(startNanos, static_cast<unsigned long long>(remainingNs));
        }
    }
    for (auto current = TClock::now(); current < deadline; current = TClock::now()) {
        if (deadline - current > std::chrono::nanoseconds(200)) {
            PreciseSpinPause();
        }
    }
}

#endif
