#include "prx/libSceAgcDriver/Execution/include/ThreadPriority.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <sys/qos.h>

namespace AgcDriver {

namespace {

ThreadPriorityMode RequestedMode() {
    static const ThreadPriorityMode mode = ParseThreadPriorityMode(std::getenv("APS5_THREAD_PRIORITY"));
    return mode;
}

void LogOnce(const char* role, const std::string& text) {
    static std::mutex mutex;
    static auto& seen = *new std::set<std::string>;
    std::lock_guard lock(mutex);
    if (!seen.insert(std::string(role) + "|" + text).second) return;
    std::fprintf(stderr, "[thread-priority] %s: %s\n", role, text.c_str());
}

void Raise(const char* role) {
    if (RequestedMode() == ThreadPriorityMode::Realtime) {
        mach_timebase_info_data_t timebase{};
        mach_timebase_info(&timebase);
        const auto ticks = [&](std::uint64_t nanos) {
            return static_cast<std::uint32_t>(nanos * timebase.denom / timebase.numer);
        };
        thread_time_constraint_policy_data_t policy{ticks(1000000), ticks(500000), ticks(1000000), TRUE};
        const auto status = thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                                              reinterpret_cast<thread_policy_t>(&policy), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
        if (status != KERN_SUCCESS)
            throw std::runtime_error(std::string("APS5_THREAD_PRIORITY=rt: ") + role + " time-constraint policy refused (kern_return " + std::to_string(status) + ")");
        LogOnce(role, "Mach time-constraint policy");
        return;
    }
    const int error = pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    if (error != 0)
        throw std::runtime_error(std::string("APS5_THREAD_PRIORITY=high: ") + role + " user-interactive QoS refused: " + std::strerror(error));
    LogOnce(role, "user-interactive QoS");
}

}

ThreadPriorityMode ParseThreadPriorityMode(const char* text) {
    if (text == nullptr || *text == '\0' || std::strcmp(text, "off") == 0) return ThreadPriorityMode::Off;
    if (std::strcmp(text, "high") == 0) return ThreadPriorityMode::High;
    if (std::strcmp(text, "rt") == 0) return ThreadPriorityMode::Realtime;
    throw std::invalid_argument(std::string("APS5_THREAD_PRIORITY=") + text + " is not off, high or rt");
}

void RaiseWorkerThreadPriority(const char* role) {
    if (RequestedMode() == ThreadPriorityMode::Off) return;
    Raise(role);
}

}
