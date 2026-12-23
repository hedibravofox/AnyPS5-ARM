#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALCOMPILEBUDGET_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALCOMPILEBUDGET_HPP

#import <Foundation/Foundation.h>

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace AgcDriver::Metal {

struct CompileBudget {
    std::mutex mutex;
    std::condition_variable freed;
    std::size_t bytes = 0;
    std::uint64_t tickets = 0;
    std::uint64_t served = 0;
};

inline constexpr std::size_t CompileBytesAtOnce = 10'000'000;
inline constexpr std::size_t UncountedCompileBytes = 250'000;

class CompileShare {
public:
    CompileShare(CompileBudget& owner, std::size_t bytes) : budget(owner), share(bytes < UncountedCompileBytes ? 0 : std::min(bytes, CompileBytesAtOnce)) {
        if (share == 0) return;
        std::unique_lock lock(budget.mutex);
        const auto ticket = budget.tickets++;
        budget.freed.wait(lock, [&] { return budget.served == ticket && budget.bytes + share <= CompileBytesAtOnce; });
        budget.bytes += share;
        ++budget.served;
        lock.unlock();
        budget.freed.notify_all();
    }

    ~CompileShare() {
        if (share == 0) return;
        {
            std::lock_guard lock(budget.mutex);
            budget.bytes -= share;
        }
        budget.freed.notify_all();
    }

    CompileShare(const CompileShare&) = delete;
    CompileShare& operator=(const CompileShare&) = delete;

private:
    CompileBudget& budget;
    std::size_t share;
};

template<typename TBuild>
auto BuildWithRetry(CompileBudget& budget, std::size_t bytes, NSError* __strong& error, TBuild&& build) {
    {
        CompileShare share(budget, bytes);
        if (auto result = build(); result != nil) return result;
    }
    if (error != nil && ([error.localizedDescription containsString:@"program_source:"] || [error.localizedDescription containsString:@"aps5_missing_slot_"])) return decltype(build())(nil);
    std::fprintf(stderr, "[metal] a compile of %zu source bytes failed, trying again alone: %s\n", bytes, error != nil ? error.localizedDescription.UTF8String : "unknown error");
    error = nil;
    CompileShare alone(budget, CompileBytesAtOnce);
    return build();
}

}

#endif
