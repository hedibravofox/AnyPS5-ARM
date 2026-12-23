#include "prx/libSceAgcDriver/Execution/include/WorkerSampler.hpp"
#include "prx/libSceAgcDriver/Execution/include/Mutex.hpp"
#include "prx/libc/include/HostThread.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __APPLE__
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <dlfcn.h>
#include <map>
#include <mutex>
#include <pthread.h>
#include <mach/mach.h>
#include <string>
#include <thread>
#include <vector>
#endif

namespace AgcDriver {

#if defined(__APPLE__)
namespace {

// Debug aid: APS5_SAMPLE_WORKER=<file> samples the registered threads (queue 0's worker, the draw
// committer) every millisecond: the sampler suspends each one, reads its x86 registers through Mach
// (Rosetta reports the translated state) and walks its frame pointers, then resumes it before it
// allocates anything. Every 20 s <file> gets each thread's hottest frames and stacks as
// "module+offset" for atos. (SIGPROF does not work: Rosetta delivers it at system calls only.)
constexpr int SampleDepth = 24;
constexpr int MaxThreads = 8;

struct SampledThread {
    thread_act_t port = MACH_PORT_NULL;
    std::uintptr_t stackLow = 0;
    std::uintptr_t stackHigh = 0;
    std::string name;
};

SampledThread threads[MaxThreads];
std::atomic<int> threadCount{0};
std::mutex registerMutex;
std::string outputPath;
std::thread samplerThread;
std::atomic<bool> stopping{false};

int Walk(const SampledThread& thread, std::uintptr_t* pcs) {
#if defined(__aarch64__)
    arm_thread_state64_t state{};
    mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
    constexpr thread_state_flavor_t flavor = ARM_THREAD_STATE64;
#else
    x86_thread_state64_t state{};
    mach_msg_type_number_t count = x86_THREAD_STATE64_COUNT;
    constexpr thread_state_flavor_t flavor = x86_THREAD_STATE64;
#endif
    if (thread_suspend(thread.port) != KERN_SUCCESS) return 0;
    int depth = 0;
    if (thread_get_state(thread.port, flavor, reinterpret_cast<thread_state_t>(&state), &count) == KERN_SUCCESS) {
#if defined(__aarch64__)
        pcs[depth++] = static_cast<std::uintptr_t>(arm_thread_state64_get_pc(state));
        auto frame = static_cast<std::uintptr_t>(arm_thread_state64_get_fp(state));
#else
        pcs[depth++] = static_cast<std::uintptr_t>(state.__rip);
        auto frame = static_cast<std::uintptr_t>(state.__rbp);
#endif
        while (depth < SampleDepth && frame >= thread.stackLow && frame + 16 <= thread.stackHigh && (frame & 7) == 0) {
            const auto* words = reinterpret_cast<const std::uintptr_t*>(frame);
            if (words[1] == 0) break;
            pcs[depth++] = words[1];
            if (words[0] <= frame) break;
            frame = words[0];
        }
    }
    thread_resume(thread.port);
    return depth;
}

std::string Frame(std::uintptr_t pc) {
    Dl_info info{};
    char text[160];
    if (::dladdr(reinterpret_cast<void*>(pc), &info) && info.dli_fname != nullptr) {
        const char* name = std::strrchr(info.dli_fname, '/');
        std::snprintf(text, sizeof(text), "%s+0x%llx", name ? name + 1 : info.dli_fname, static_cast<unsigned long long>(pc - reinterpret_cast<std::uintptr_t>(info.dli_fbase)));
    } else {
        std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(pc));
    }
    return text;
}

void Run() {
    std::map<std::pair<int, std::vector<std::uintptr_t>>, std::uint64_t> stacks;
    std::map<std::pair<int, std::uintptr_t>, std::pair<std::uint64_t, std::uint64_t>> frames;
    std::uint64_t total[MaxThreads] = {};
    auto flushed = std::chrono::steady_clock::now();
    const auto write = [&] {
        std::FILE* file = std::fopen(outputPath.c_str(), "w");
        if (file == nullptr) return;
        for (int t = 0; t < threadCount.load(); ++t) {
            std::fprintf(file, "thread %s: %llu samples\n", threads[t].name.c_str(), static_cast<unsigned long long>(total[t]));
            std::vector<std::pair<std::uintptr_t, std::pair<std::uint64_t, std::uint64_t>>> hot;
            for (const auto& [key, value] : frames) if (key.first == t) hot.emplace_back(key.second, value);
            std::sort(hot.begin(), hot.end(), [](const auto& a, const auto& b) { return a.second.second > b.second.second; });
            std::fprintf(file, " inclusive (frame self inclusive):\n");
            for (std::size_t i = 0; i < hot.size() && i < 80; ++i) std::fprintf(file, "  %s %llu %llu\n", Frame(hot[i].first).c_str(), static_cast<unsigned long long>(hot[i].second.first), static_cast<unsigned long long>(hot[i].second.second));
            std::sort(hot.begin(), hot.end(), [](const auto& a, const auto& b) { return a.second.first > b.second.first; });
            std::fprintf(file, " self:\n");
            for (std::size_t i = 0; i < hot.size() && i < 60; ++i) std::fprintf(file, "  %s %llu %llu\n", Frame(hot[i].first).c_str(), static_cast<unsigned long long>(hot[i].second.first), static_cast<unsigned long long>(hot[i].second.second));
            std::vector<std::pair<const std::vector<std::uintptr_t>*, std::uint64_t>> top;
            for (const auto& [key, count] : stacks) if (key.first == t) top.emplace_back(&key.second, count);
            std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            std::fprintf(file, " stacks:\n");
            for (std::size_t i = 0; i < top.size() && i < 400; ++i) {
                std::fprintf(file, "  %llu", static_cast<unsigned long long>(top[i].second));
                for (const auto pc : *top[i].first) std::fprintf(file, " %s", Frame(pc).c_str());
                std::fprintf(file, "\n");
            }
        }
        std::fclose(file);
    };
    std::uintptr_t pcs[SampleDepth];
    while (!stopping.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        for (int t = 0; t < threadCount.load(std::memory_order_acquire); ++t) {
            const int depth = Walk(threads[t], pcs);
            if (depth == 0) continue;
            std::vector<std::uintptr_t> stack(pcs, pcs + depth);
            ++stacks[{t, stack}];
            ++total[t];
            ++frames[{t, stack.front()}].first;
            std::sort(stack.begin(), stack.end());
            stack.erase(std::unique(stack.begin(), stack.end()), stack.end());
            for (const auto pc : stack) ++frames[{t, pc}].second;
        }
        if (std::chrono::steady_clock::now() - flushed > std::chrono::seconds(20)) {
            // Each write covers the last 20 s alone.
            write();
            stacks.clear();
            frames.clear();
            std::fill(std::begin(total), std::end(total), 0);
            flushed = std::chrono::steady_clock::now();
        }
    }
    write();
}

}

void SampleCurrentThread(const char* name) {
    const char* path = std::getenv("APS5_SAMPLE_WORKER");
    if (path == nullptr) return;
    std::lock_guard lock(registerMutex);
    const int slot = threadCount.load();
    if (slot >= MaxThreads) return;
    auto& thread = threads[slot];
    thread.port = pthread_mach_thread_np(pthread_self());
    thread.stackHigh = reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(pthread_self()));
    thread.stackLow = thread.stackHigh - pthread_get_stacksize_np(pthread_self());
    thread.name = name;
    threadCount.store(slot + 1, std::memory_order_release);
    if (!samplerThread.joinable()) {
        outputPath = path;
        samplerThread = std::thread(Run);
    }
}

// Every queue worker calls this with its queue id (upstream): only queue 0's worker is sampled here.
void StartWorkerSampler(std::uint32_t queue) {
    if (queue == 0) SampleCurrentThread("queue 0");
}

bool ReadableStackRegion(std::uint64_t, std::uint64_t&, std::uint64_t&) { return false; }

void StopWorkerSampler() {
    if (!samplerThread.joinable()) return;
    stopping.store(true);
    samplerThread.join();
}

// The draw committer registers itself through SampleCurrentThread.
void StartCommitterSampler() {}
#else
bool ReadableStackRegion(std::uint64_t, std::uint64_t&, std::uint64_t&) { return false; }
void StartWorkerSampler(std::uint32_t) {}
void StartCommitterSampler() {}
void StopWorkerSampler() {}
void SampleCurrentThread(const char*) {}
#endif

}
