#include "tests/HostMainThread.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

extern "C" void Aps5RunOnMainThread_nid_no_patch(void (*function)(void*), void* context);

namespace {

using Clock = std::chrono::steady_clock;

void Require(bool value, const char* what) {
    if (value) return;
    std::fprintf(stderr, "check failed: %s\n", what);
    std::_Exit(1);
}

void Set(void* flag) {
    static_cast<std::atomic<bool>*>(flag)->store(true);
}

void ServeEventsFor(std::chrono::milliseconds time, const std::atomic<bool>& stop) {
    const auto end = Clock::now() + time;
    while (!stop.load() && Clock::now() < end) CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.001, false);
}

void CheckMainQueueRunsInsideCall(void*) {
    Require(pthread_main_np() != 0, "the call runs on the main thread");
    std::atomic<bool> ran {false};
    dispatch_async_f(dispatch_get_main_queue(), &ran, Set);
    ServeEventsFor(std::chrono::seconds(5), ran);
    Require(ran.load(), "work for the main queue runs while a call serves events");
}

void CheckNestedCallRunsInPlace(void*) {
    std::atomic<bool> ran {false};
    Aps5RunOnMainThread_nid_no_patch(Set, &ran);
    Require(ran.load(), "a call from the main thread runs in place");
}

struct Overlap {
    std::atomic<bool> second {false};
    std::thread caller;
};

void CheckCallsDoNotOverlap(void* context) {
    auto& overlap = *static_cast<Overlap*>(context);
    overlap.caller = std::thread([&overlap] { Aps5RunOnMainThread_nid_no_patch(Set, &overlap.second); });
    ServeEventsFor(std::chrono::milliseconds(200), overlap.second);
    Require(!overlap.second.load(), "a call waits until the one before it has returned");
}

void CountCall(void* count) {
    ++*static_cast<int*>(count);
}

int Run(int, char**) {
    alarm(15);
    Aps5RunOnMainThread_nid_no_patch(CheckMainQueueRunsInsideCall, nullptr);
    Aps5RunOnMainThread_nid_no_patch(CheckNestedCallRunsInPlace, nullptr);
    Overlap overlap;
    Aps5RunOnMainThread_nid_no_patch(CheckCallsDoNotOverlap, &overlap);
    overlap.caller.join();
    Require(overlap.second.load(), "a call that waited runs after the one before it");
    constexpr int Threads = 4;
    constexpr int Calls = 2000;
    int count = 0;
    std::vector<std::thread> threads;
    for (int index = 0; index < Threads; ++index) {
        threads.emplace_back([&count] {
            for (int call = 0; call < Calls; ++call) Aps5RunOnMainThread_nid_no_patch(CountCall, &count);
        });
    }
    for (auto& thread : threads) thread.join();
    Require(count == Threads * Calls, "every call from every thread ran once");
    return 0;
}

}

int main(int argc, char** argv) {
    return RunWithHostMainThread<Run>(argc, argv);
}
