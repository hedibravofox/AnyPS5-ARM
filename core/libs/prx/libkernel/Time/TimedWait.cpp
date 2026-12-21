#include "prx/libkernel/Time/include/TimedWait.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <vector>

#include <cerrno>
#include <csignal>
#include <pthread.h>
#include <system_error>
#include <time.h>

namespace TimedWait {

namespace {

constexpr std::uint64_t SHORT_SLEEP_NANOS = 50000ULL;
constexpr std::uint64_t SHORT_SLEEP_SPIN_RUN_NANOS = 1000000ULL;
constexpr unsigned SHORT_SLEEP_PAUSES_PER_CLOCK_READ = 8;
constexpr std::uint64_t LEAD_NANOS = 20000ULL;

std::mutex& ChangeSleepersMutex() {
    static std::mutex mutex;
    return mutex;
}

std::atomic<std::uint64_t>& ChangeSleeperCount() {
    static std::atomic<std::uint64_t> count{0};
    return count;
}

std::condition_variable& ChangeCondition() {
    static std::condition_variable condition;
    return condition;
}

struct ThreadWaitState {
    std::atomic<int> own{0};
    std::atomic<int>* bound = &own;
    int timerDepth = 0;
};

struct DeferredDrain {
    void (*run)(void*);
    void* argument;
};

std::mutex drainBoxesLock;
std::unordered_map<unsigned long, std::vector<DeferredDrain>> drainBoxes;
ThreadWaitState& WaitState() {
    static thread_local ThreadWaitState state;
    return state;
}


}  // namespace


void Condition::NotifyOne() {
    if (coarseWaiters.load(std::memory_order_seq_cst) != 0) coarse.notify_one();
}

void Condition::NotifyAll() {
    if (coarseWaiters.load(std::memory_order_seq_cst) != 0) coarse.notify_all();
}

namespace {

constinit thread_local std::atomic<int> deferralDepth{0};
constinit thread_local std::atomic<int> deferredSignal{0};

class DeliveryAllowance {
public:
    DeliveryAllowance() : depth(deferralDepth.exchange(0)) { DeliverDeferred(); }
    ~DeliveryAllowance() { deferralDepth.store(depth); }
    DeliveryAllowance(const DeliveryAllowance&) = delete;
    DeliveryAllowance& operator=(const DeliveryAllowance&) = delete;

private:
    int depth;
};

}

DeliveryDeferral::DeliveryDeferral() {
    deferralDepth.fetch_add(1);
}

DeliveryDeferral::~DeliveryDeferral() {
    deferralDepth.fetch_sub(1);
}

void DeliverDeferred() {
    if (deferralDepth.load() != 0) return;
    const int signum = deferredSignal.exchange(0);
    if (signum != 0) pthread_kill(pthread_self(), signum);
}

bool DeferDelivery(int signum) {
    if (deferralDepth.load() == 0) return false;
    deferredSignal.store(signum);
    return true;
}

#ifdef __APPLE__
SingleWaiterCondition::SingleWaiterCondition() : semaphore(dispatch_semaphore_create(0)) {
    if (semaphore == nullptr) throw std::runtime_error("TimedWait: cannot create a wait semaphore");
}

SingleWaiterCondition::~SingleWaiterCondition() {
    dispatch_release(semaphore);
}

void SingleWaiterCondition::NotifyOne() {
    dispatch_semaphore_signal(semaphore);
}

bool SingleWaiterCondition::waitSignal(const std::uint64_t* deadlineNanos) {
    DeliveryAllowance allowance;
    const HostErrnoKept kept;
    if (deadlineNanos == nullptr) return dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER) == 0;
    const std::uint64_t now = NowNanos();
    const std::uint64_t remaining = *deadlineNanos > now ? *deadlineNanos - now : 0;
    const dispatch_time_t deadline = remaining >= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) ? DISPATCH_TIME_FOREVER : dispatch_time(DISPATCH_TIME_NOW, static_cast<std::int64_t>(remaining));
    return dispatch_semaphore_wait(semaphore, deadline) == 0;
}
#else
SingleWaiterCondition::SingleWaiterCondition() {
    if (sem_init(&semaphore, 0, 0) != 0) throw std::system_error(errno, std::generic_category(), "TimedWait: cannot create a wait semaphore");
}

SingleWaiterCondition::~SingleWaiterCondition() {
    sem_destroy(&semaphore);
}

void SingleWaiterCondition::NotifyOne() {
    sem_post(&semaphore);
}

bool SingleWaiterCondition::waitSignal(const std::uint64_t* deadlineNanos) {
    DeliveryAllowance allowance;
    timespec deadline{};
    if (deadlineNanos != nullptr) deadline = {static_cast<time_t>(*deadlineNanos / 1000000000ULL), static_cast<long>(*deadlineNanos % 1000000000ULL)};
    for (;;) {
        const int result = deadlineNanos == nullptr ? sem_wait(&semaphore) : sem_clockwait(&semaphore, CLOCK_MONOTONIC, &deadline);
        if (result == 0) return true;
        if (errno == ETIMEDOUT) return false;
        if (errno != EINTR) throw std::system_error(errno, std::generic_category(), "TimedWait: cannot wait for a wait semaphore");
    }
}
#endif


void BindThreadWaitState(std::atomic<int>* state) {
    auto& local = WaitState();
    local.bound = state != nullptr ? state : &local.own;
}

bool Coarse() {
    return true;
}

std::uint64_t TimerLateNanos() {
    return 0;
}

std::uint64_t NowNanos() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<std::uint64_t>(ts.tv_nsec);
}

std::uint64_t DeadlineNanos(std::uint64_t microseconds) {
    const std::uint64_t now = NowNanos();
    if (microseconds > (std::numeric_limits<std::uint64_t>::max() - now) / 1000ULL) return std::numeric_limits<std::uint64_t>::max();
    return now + microseconds * 1000ULL;
}

std::uint64_t RemainingMicros(std::uint64_t deadlineNanos) {
    const std::uint64_t now = NowNanos();
    return deadlineNanos > now ? (deadlineNanos - now) / 1000ULL : 0;
}

void SleepUntil(std::uint64_t deadlineNanos) {
    const std::uint64_t now = NowNanos();
    if (deadlineNanos > now) SleepNanos(deadlineNanos - now);
}

bool SleepNanosUnlessChanged(std::uint64_t nanos, const std::atomic<std::uint64_t>& counter, std::uint64_t observed) {
    const std::uint64_t deadlineNanos = NowNanos() + nanos;
    std::unique_lock lock(ChangeSleepersMutex());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(nanos);
    ChangeSleeperCount().fetch_add(1, std::memory_order_seq_cst);
    const bool changed = ChangeCondition().wait_until(lock, deadline, [&] { return counter.load(std::memory_order_seq_cst) != observed; });
    ChangeSleeperCount().fetch_sub(1, std::memory_order_seq_cst);
    return changed;
}

void WakeChangeSleepers() {
    if (ChangeSleeperCount().load(std::memory_order_seq_cst) == 0) return;
    std::lock_guard lock(ChangeSleepersMutex());
    ChangeCondition().notify_all();
}

void SleepNanos(std::uint64_t nanos) {
    if (nanos == 0) return;
    struct SleepRegistration {
        std::atomic<int>* state = WaitState().bound;
        SleepRegistration() { state->fetch_add(1, std::memory_order_seq_cst); }
        ~SleepRegistration() { state->fetch_sub(1, std::memory_order_seq_cst); }
    } registration;
    struct timespec req{};
    req.tv_sec = static_cast<time_t>(nanos / 1000000000ULL);
    req.tv_nsec = static_cast<long>(nanos % 1000000000ULL);
    // The guest's errno is the host's, and macOS nanosleep leaves ETIMEDOUT in it on success.
    const int savedErrno = errno;
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {}
    errno = savedErrno;
}

}  // namespace TimedWait
