#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/RunReport.hpp"
#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>

namespace {

struct GuestStart {
    void (*entry)(void*, void*);
    void* block;
};

struct HostStack {
    std::uintptr_t low = 0;
    std::uintptr_t high = 0;
};

struct MainCall {
    void (*function)(void*);
    void* context;
    dispatch_semaphore_t done;
};

std::atomic<bool> mainLoopRunning {false};
std::mutex mainCallsMutex;
std::deque<MainCall> mainCalls;
bool servingMainCalls = false;
GuestStart guestStart;
HostStack oldStack;
std::uintptr_t keptLow = 0;
std::size_t guestStackBytes = 0;

void* RunGuest(void* argument) {
    const auto start = *static_cast<const GuestStart*>(argument);
    LibcRunReportMilestone_nid_no_patch(1);
    start.entry(start.block, nullptr);
    std::fprintf(stderr, "guest entry returned\n");
    std::abort();
}

void KeepAlive(CFRunLoopTimerRef, void*) {}

void ServeMainCalls() {
    if (servingMainCalls) return;
    servingMainCalls = true;
    for (;;) {
        MainCall call;
        {
            std::lock_guard lock(mainCallsMutex);
            if (mainCalls.empty()) break;
            call = mainCalls.front();
            mainCalls.pop_front();
        }
        call.function(call.context);
        dispatch_semaphore_signal(call.done);
    }
    servingMainCalls = false;
}

[[noreturn]] void ServeMainQueue(void*) {
    if (oldStack.high != oldStack.low) {
        const std::uintptr_t end = keptLow > oldStack.low && keptLow < oldStack.high ? keptLow : oldStack.high;
        if (end > oldStack.low) {
            if (mach_vm_deallocate(mach_task_self(), oldStack.low, end - oldStack.low) != KERN_SUCCESS) {
                std::fprintf(stderr, "cannot release the host stack\n");
                std::abort();
            }
            GuestArena::GuestArenaReleaseHostRegion_nid_no_patch(reinterpret_cast<void*>(oldStack.low), end - oldStack.low);
        }
    }
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0) std::abort();
    if (pthread_attr_setstacksize(&attributes, guestStackBytes) != 0) std::abort();
    mainLoopRunning.store(true, std::memory_order_release);
    pthread_t thread;
    if (pthread_create(&thread, &attributes, RunGuest, &guestStart) != 0) {
        std::fprintf(stderr, "cannot start the guest thread\n");
        std::abort();
    }
    pthread_attr_destroy(&attributes);
    CFRunLoopTimerRef timer = CFRunLoopTimerCreate(nullptr, 1.0e10, 1.0e10, 0, 0, KeepAlive, nullptr);
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
    for (;;) CFRunLoopRun();
}

void MoveHostStack() {}

}

extern "C" {

[[noreturn]] void Aps5StartGuest_nid_no_patch(void (*entry)(void*, void*), void* block) {
    guestStart = {entry, block};
    LibcRunReportMilestone_nid_no_patch(0);
    guestStackBytes = std::max<std::size_t>(pthread_get_stacksize_np(pthread_self()), 8u << 20);
    MoveHostStack();
    ServeMainQueue(nullptr);
}

void Aps5RunOnMainThread_nid_no_patch(void (*function)(void*), void* context) {
    if (pthread_main_np() != 0 || !mainLoopRunning.load(std::memory_order_acquire)) {
        function(context);
        return;
    }
    const MainCall call {function, context, dispatch_semaphore_create(0)};
    if (call.done == nullptr) std::abort();
    {
        std::lock_guard lock(mainCallsMutex);
        mainCalls.push_back(call);
    }
    CFRunLoopPerformBlock(CFRunLoopGetMain(), kCFRunLoopCommonModes, ^{ ServeMainCalls(); });
    CFRunLoopWakeUp(CFRunLoopGetMain());
    dispatch_semaphore_wait(call.done, DISPATCH_TIME_FOREVER);
    dispatch_release(call.done);
}

}

