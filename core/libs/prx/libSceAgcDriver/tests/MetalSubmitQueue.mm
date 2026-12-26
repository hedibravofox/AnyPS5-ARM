#include "prx/libSceAgcDriver/Execution/include/MetalSubmit.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalSync.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

@interface FakeEvent : NSObject <MTLSharedEvent>
@property(atomic) uint64_t signaledValue;
@property(nonatomic, readonly) id<MTLDevice> device;
@property(nonatomic, copy) NSString* label;
@end

@implementation FakeEvent
@end

@interface FakeCommands : NSObject <MTLCommandBuffer>
@property(atomic) MTLCommandBufferStatus status;
@property(nonatomic, strong) NSError* error;
@property(nonatomic, readonly) CFTimeInterval GPUStartTime;
@property(nonatomic, strong) NSMutableArray* handlers;
@property(nonatomic, strong) NSMutableArray* signals;
@property(nonatomic, weak) id owner;
@property(nonatomic) NSUInteger fills;
- (void)finish:(NSError*)error;
@end

@interface FakeReport : NSObject <MTLBuffer>
@end

@implementation FakeReport {
    std::array<std::uint32_t, 8> words;
}
- (void*)contents {
    return words.data();
}
@end

@interface FakeQueue : NSObject <MTLCommandQueue>
@property(nonatomic, strong) NSMutableArray<FakeCommands*>* committed;
- (FakeCommands*)at:(NSUInteger)index;
- (NSUInteger)count;
@end

@interface FakeBlit : NSObject <MTLBlitCommandEncoder>
@property(nonatomic, copy) NSString* label;
@property(nonatomic, strong) FakeCommands* commands;
@end

@implementation FakeBlit
- (void)waitForFence:(id<MTLFence>)fence {
}
- (void)updateFence:(id<MTLFence>)fence {
}
- (void)fillBuffer:(id<MTLBuffer>)buffer range:(NSRange)range value:(uint8_t)value {
    ++self.commands.fills;
}
- (void)endEncoding {
}
@end

@implementation FakeCommands
- (id<MTLBlitCommandEncoder>)blitCommandEncoder {
    FakeBlit* blit = [FakeBlit new];
    blit.commands = self;
    return blit;
}
- (instancetype)init {
    self = [super init];
    self.handlers = [NSMutableArray new];
    self.signals = [NSMutableArray new];
    self.status = MTLCommandBufferStatusNotEnqueued;
    return self;
}
- (void)addCompletedHandler:(MTLCommandBufferHandler)handler {
    if (self.status != MTLCommandBufferStatusNotEnqueued) std::abort();
    [self.handlers addObject:[handler copy]];
}
- (void)encodeSignalEvent:(id<MTLEvent>)event value:(uint64_t)value {
    [self.signals addObject:@[event, @(value)]];
}
- (void)encodeWaitForEvent:(id<MTLEvent>)event value:(uint64_t)value {
}
- (void)commit {
    if (self.status != MTLCommandBufferStatusNotEnqueued) std::abort();
    self.status = MTLCommandBufferStatusCommitted;
    FakeQueue* queue = self.owner;
    @synchronized(queue) {
        [queue.committed addObject:self];
    }
}
- (void)finish:(NSError*)error {
    if (self.status != MTLCommandBufferStatusCommitted) std::abort();
    self.error = error;
    if (error == nil) {
        for (NSArray* signal in self.signals) {
            if ([signal[0] isKindOfClass:[FakeEvent class]]) static_cast<FakeEvent*>(signal[0]).signaledValue = [signal[1] unsignedLongLongValue];
        }
    }
    self.status = error == nil ? MTLCommandBufferStatusCompleted : MTLCommandBufferStatusError;
    for (MTLCommandBufferHandler handler in self.handlers) handler(self);
    [self.handlers removeAllObjects];
}
@end

@implementation FakeQueue
- (instancetype)init {
    self = [super init];
    self.committed = [NSMutableArray new];
    return self;
}
- (id<MTLCommandBuffer>)commandBufferWithDescriptor:(MTLCommandBufferDescriptor*)descriptor {
    FakeCommands* commands = [FakeCommands new];
    commands.owner = self;
    return commands;
}
- (FakeCommands*)at:(NSUInteger)index {
    @synchronized(self) {
        return self.committed[index];
    }
}
- (NSUInteger)count {
    @synchronized(self) {
        return self.committed.count;
    }
}
@end

@interface FakeDevice : NSObject <MTLDevice>
@end

@implementation FakeDevice
- (id<MTLSharedEvent>)newSharedEvent {
    return [FakeEvent new];
}
- (id<MTLEvent>)newEvent {
    return [FakeEvent new];
}
@end

using namespace AgcDriver::Metal;

namespace {

[[noreturn]] void End(const char* what) {
    std::fprintf(stderr, "%s\n", what);
    std::_Exit(1);
}

void Expect(bool holds, const std::string& what) {
    if (!holds) End(what.c_str());
}

constexpr std::uint64_t Brief = 20'000'000;
constexpr auto Patience = std::chrono::seconds(10);

template<typename Function>
Function Loaded(const char* name) {
    const auto find = reinterpret_cast<PFN_vkGetDeviceProcAddr>(VulkanOnMetalInstanceProcAddr()(VK_NULL_HANDLE, "vkGetDeviceProcAddr"));
    const auto found = reinterpret_cast<Function>(find(VK_NULL_HANDLE, name));
    Expect(found != nullptr, std::string("the layer has no ") + name);
    return found;
}

struct Rig {
    FakeQueue* metal = [FakeQueue new];
    Device device;
    VkDevice handle = reinterpret_cast<VkDevice>(&device);
    VkCommandPool pool = VK_NULL_HANDLE;
    VkSemaphore order = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::vector<VkCommandBuffer> lists;

    Rig() {
        device.metal = [FakeDevice new];
        device.commands = metal;
        device.queue = std::make_unique<Queue>();
        device.queue->device = &device;
        queue = reinterpret_cast<VkQueue>(device.queue.get());
        const VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        Expect(Loaded<PFN_vkCreateCommandPool>("vkCreateCommandPool")(handle, &info, nullptr, &pool) == VK_SUCCESS, "no command pool");
        order = Timeline();
    }

    ~Rig() {
        device.queue->StopEncoder();
        for (const auto list : lists) DestroyCommandList(list);
        Loaded<PFN_vkDestroyCommandPool>("vkDestroyCommandPool")(handle, pool, nullptr);
    }

    VkSemaphore Timeline() {
        VkSemaphore made = VK_NULL_HANDLE;
        Expect(CreateSemaphore(handle, true, 0, made) == VK_SUCCESS, "no semaphore");
        return made;
    }

    VkCommandBuffer List() {
        const VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        VkCommandBuffer made = VK_NULL_HANDLE;
        Expect(Loaded<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(handle, &info, &made) == VK_SUCCESS, "no command list");
        return made;
    }

    QueueSerial New(std::uint64_t mark, std::span<const SubmitPoint> waits = {}) {
        const auto list = lists.emplace_back(MakeCommandList(handle));
        const std::array signals{SubmitPoint{order, mark}};
        return SubmitLists(queue, std::span(&list, 1), waits, signals);
    }

    void Old(std::uint64_t mark, VkFence fence = VK_NULL_HANDLE) {
        const auto list = List();
        const VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, nullptr, 0, nullptr, 1, &mark};
        const VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO, &timeline, 0, nullptr, nullptr, 1, &list, 1, &order};
        Expect(Loaded<PFN_vkQueueSubmit>("vkQueueSubmit")(queue, 1, &info, fence) == VK_SUCCESS, "an old submission was refused");
    }

    void Encoded() { device.queue->Drain(); }

    std::uint64_t Mark(NSUInteger index) {
        FakeCommands* commands = [metal at:index];
        Expect(commands.signals.count == 1, "a command buffer has " + std::to_string(commands.signals.count) + " signals");
        return [commands.signals[0][1] unsignedLongLongValue];
    }

    void Finish(NSUInteger index, bool fails = false) {
        [[metal at:index] finish:fails ? [NSError errorWithDomain:@"fake" code:1 userInfo:@{NSLocalizedDescriptionKey : @"the fake GPU failed"}] : nil];
    }
};

void OldAndNewKeepTheirOrder() {
    Rig rig;
    rig.Old(1);
    const auto second = rig.New(2);
    rig.Old(3);
    const auto fourth = rig.New(4);
    rig.New(5);
    rig.Old(6);
    rig.Encoded();
    Expect([rig.metal count] == 6, "not every submission was committed");
    for (NSUInteger i = 0; i < 6; ++i) Expect(rig.Mark(i) == i + 1, "submission " + std::to_string(i + 1) + " was committed as " + std::to_string(rig.Mark(i)));
    Expect(second.value == 2 && fourth.value == 4, "old and new submissions do not share one count");
    for (NSUInteger i = 0; i < 6; ++i) {
        rig.Finish(i);
        Expect(ReachedSerial(rig.queue).value == i + 1, "a finished submission is not reached");
    }
}

void HeldSubmissionsWaitForTheirSignal() {
    Rig rig;
    const auto open = rig.Timeline();
    const std::array waits{SubmitPoint{open, 7}};
    const auto held = rig.New(1, waits);
    rig.Old(2);
    const auto after = rig.New(3);
    rig.Encoded();
    Expect([rig.metal count] == 0, "a submission that waits for an open value was committed, or a later one passed it");
    Expect(WaitForSerial(rig.queue, held, Brief) == QueueWait::TimedOut, "a held submission counts as done");
    Expect(SignalSemaphore(rig.handle, open, 7) == VK_SUCCESS, "the signal was refused");
    Expect([rig.metal count] == 3, "the held submissions were not committed after the signal");
    for (NSUInteger i = 0; i < 3; ++i) Expect(rig.Mark(i) == i + 1, "held submissions changed their order");
    for (NSUInteger i = 0; i < 3; ++i) rig.Finish(i);
    Expect(WaitForSerial(rig.queue, after, WaitForever) == QueueWait::Reached, "the last submission is not reached");
}

void ReachedComesFromTheHandler() {
    Rig rig;
    const auto first = rig.New(1);
    const auto second = rig.New(2);
    rig.Encoded();
    FakeEvent* event = [rig.metal at:0].signals[0][0];
    event.signaledValue = 2;
    Expect(ReachedSerial(rig.queue).value == 0, "an event value counts as done");
    Expect(WaitForSerial(rig.queue, first, 0) == QueueWait::TimedOut, "a wait without time does not time out");
    rig.Finish(1);
    Expect(ReachedSerial(rig.queue).value == 0, "a later handler announces an earlier submission");
    Expect(WaitForSerial(rig.queue, second, Brief) == QueueWait::TimedOut, "a submission is reached before the one ahead of it");
    rig.Finish(0);
    Expect(ReachedSerial(rig.queue) == second, "both handlers ran and the count did not follow");
}

void WaitsEndWithTheHandler() {
    Rig rig;
    const auto serial = rig.New(1);
    rig.Encoded();
    auto waited = std::async(std::launch::async, [&] { return WaitForSerial(rig.queue, serial, WaitForever); });
    auto idle = std::async(std::launch::async, [&] { return WaitUntilIdle(rig.queue); });
    Expect(waited.wait_for(std::chrono::milliseconds(250)) == std::future_status::timeout, "a wait ended before the GPU");
    Expect(idle.wait_for(std::chrono::milliseconds(0)) == std::future_status::timeout, "an idle wait ended before the GPU");
    rig.Finish(0);
    Expect(waited.wait_for(Patience) == std::future_status::ready && waited.get() == QueueWait::Reached, "the wait did not end with the handler");
    Expect(idle.wait_for(Patience) == std::future_status::ready && idle.get() == QueueWait::Reached, "the idle wait did not end with the handler");
}

void ALostQueueEndsWaits() {
    Rig rig;
    const auto first = rig.New(1);
    const auto second = rig.New(2);
    const auto third = rig.New(3);
    rig.Encoded();
    rig.Finish(0);
    auto waited = std::async(std::launch::async, [&] { return WaitForSerial(rig.queue, third, WaitForever); });
    Expect(waited.wait_for(std::chrono::milliseconds(150)) == std::future_status::timeout, "a wait ended before the GPU");
    rig.Finish(1, true);
    Expect(waited.wait_for(Patience) == std::future_status::ready && waited.get() == QueueWait::Lost, "a wait does not end when the queue is lost");
    rig.Finish(2);
    Expect(ReachedSerial(rig.queue) == first, "a submission after the failure counts as reached");
    Expect(WaitForSerial(rig.queue, first, WaitForever) == QueueWait::Reached, "a submission before the failure is lost");
    Expect(WaitForSerial(rig.queue, second, WaitForever) == QueueWait::Lost && WaitForSerial(rig.queue, third, WaitForever) == QueueWait::Lost, "a failed submission is not lost");
    Expect(WaitUntilIdle(rig.queue) == QueueWait::Lost, "an idle wait hides the loss");
    Expect(QueueLost(rig.queue) && QueueLossReason(rig.queue) == "the fake GPU failed", "the reason of the loss is missing");
    bool refused = false;
    try {
        rig.New(4);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    Expect(refused, "a lost queue takes a submission");
}

void HeldSubmissionsEndWithALostQueue() {
    Rig rig;
    const auto open = rig.Timeline();
    rig.New(1);
    const std::array waits{SubmitPoint{open, 1}};
    const auto held = rig.New(2, waits);
    rig.Encoded();
    rig.Finish(0, true);
    Expect(WaitForSerial(rig.queue, held, WaitForever) == QueueWait::Lost && WaitUntilIdle(rig.queue) == QueueWait::Lost, "a held submission does not end with the queue");
    Expect(SignalSemaphore(rig.handle, open, 1) == VK_SUCCESS && [rig.metal count] == 1, "a lost queue commits a held submission");
}

std::string LossMessage(VkQueue queue) {
    try {
        ThrowLost(queue, "waiting for a test");
    } catch (const std::runtime_error& error) {
        return error.what();
    }
}

void OnlyAWaitAsksTheLoopGuard() {
    Rig rig;
    rig.device.loopGuard.rounds = 1;
    rig.device.loopGuard.report = [FakeReport new];
    const auto serial = rig.New(1);
    rig.Encoded();
    rig.Finish(0);
    auto* words = static_cast<std::uint32_t*>(rig.device.loopGuard.report.contents);
    words[4] = 1;
    words[0] = 1;
    Expect(WatchSerial(rig.queue, serial, WaitForever) == QueueWait::Reached && !rig.device.loopGuard.raised.load(), "a watcher asks the loop guard");
    bool told = false;
    try {
        static_cast<void>(WaitForSerial(rig.queue, serial, WaitForever));
    } catch (const std::runtime_error& error) {
        told = std::string(error.what()).find("loop guard") != std::string::npos;
    }
    Expect(told, "the first wait after a stop does not report it");
    Expect(WaitForSerial(rig.queue, serial, WaitForever) == QueueWait::Lost, "a later wait hides the stop");
}

void TheLoopGuardIsNamed() {
    Rig rig;
    Expect(QueueLossReason(rig.queue).empty(), "a working queue names a loss");
    rig.device.loopGuard.raised.store(true);
    Expect(LossMessage(rig.queue).find("loop guard") != std::string::npos, "a stop by the loop guard is not named");
}

void UnknownSerialsAreRefused() {
    Rig rig;
    bool refused = false;
    try {
        static_cast<void>(WaitForSerial(rig.queue, QueueSerial{1}, 0));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    Expect(refused, "a wait for a serial that was never submitted is accepted");
    Expect(WaitForSerial(rig.queue, QueueSerial{}, WaitForever) == QueueWait::Reached && WaitUntilIdle(rig.queue) == QueueWait::Reached && !QueueLost(rig.queue), "an unused queue is not idle");
}

void OldFencesStillWork() {
    Rig rig;
    VkFence fence = VK_NULL_HANDLE;
    Expect(CreateFence(rig.handle, false, fence) == VK_SUCCESS, "no fence");
    rig.New(1);
    rig.Old(2, fence);
    rig.Encoded();
    rig.Finish(0);
    Expect(FenceStatus(rig.handle, fence) == VK_NOT_READY, "a fence of a later submission is signalled");
    rig.Finish(1);
    Expect(FenceStatus(rig.handle, fence) == VK_SUCCESS && ReachedSerial(rig.queue).value == 2, "a fence and its serial do not agree");
    DestroyFence(rig.handle, fence);
}

void AListIsSubmittedOnce() {
    Rig rig;
    const auto list = MakeCommandList(rig.handle);
    DeviceMemory memory;
    Buffer buffer;
    buffer.size = 64;
    buffer.memory = &memory;
    FillBuffer(list, reinterpret_cast<VkBuffer>(&buffer), 0, 64, 0);
    const auto serial = SubmitLists(rig.queue, std::span(&list, 1));
    bool refused = false;
    try {
        SubmitLists(rig.queue, std::span(&list, 1));
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    DestroyCommandList(list);
    rig.Encoded();
    Expect(refused, "a command list is accepted a second time");
    Expect(LastSubmitted(rig.queue) == serial, "a refused submission used a serial");
    Expect([rig.metal count] == 1 && [rig.metal at:0].fills == 1, "a submission does not hold the commands of its list");
    rig.Finish(0);
    Expect(WaitForSerial(rig.queue, serial, WaitForever) == QueueWait::Reached, "the submission is not reached");
}

void ThreadsKeepOneCount() {
    Rig rig;
    std::vector<std::thread> threads;
    std::array<std::vector<std::uint64_t>, 4> serials;
    std::mutex submitting;
    for (std::size_t t = 0; t < serials.size(); ++t) {
        threads.emplace_back([&, t] {
            for (std::uint32_t i = 0; i < 25; ++i) {
                std::lock_guard lock(submitting);
                serials[t].push_back(SubmitLists(rig.queue, {}).value);
            }
        });
    }
    for (auto& thread : threads) thread.join();
    std::set<std::uint64_t> all;
    for (const auto& own : serials) {
        Expect(std::ranges::is_sorted(own), "a thread sees its serials fall");
        all.insert(own.begin(), own.end());
    }
    Expect(all.size() == 100 && *all.begin() == 1 && *all.rbegin() == 100, "serials repeat or leave gaps");
    rig.Encoded();
    for (NSUInteger i = 0; i < 100; ++i) rig.Finish(i);
    Expect(WaitUntilIdle(rig.queue) == QueueWait::Reached && ReachedSerial(rig.queue).value == 100, "not every submission is reached");
}

}

int main() {
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(30));
        End("Metal submit queue: a wait did not end within 30 s");
    }).detach();
    @autoreleasepool {
        try {
            OldAndNewKeepTheirOrder();
            HeldSubmissionsWaitForTheirSignal();
            ReachedComesFromTheHandler();
            WaitsEndWithTheHandler();
            ALostQueueEndsWaits();
            HeldSubmissionsEndWithALostQueue();
            OnlyAWaitAsksTheLoopGuard();
            TheLoopGuardIsNamed();
            UnknownSerialsAreRefused();
            OldFencesStillWork();
            AListIsSubmittedOnce();
            ThreadsKeepOneCount();
        } catch (const std::exception& error) {
            End(error.what());
        }
    }
    std::puts("Metal submit queue tests passed");
    return 0;
}
