#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "MetalBufferDouble.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace AgcDriver::Graphics;
namespace Metal = AgcDriver::Metal;

namespace {

enum class Mode { Unlocked, Locked };

constexpr std::array<Mode, 2> Modes{Mode::Unlocked, Mode::Locked};

const char* Name(Mode mode) {
    return mode == Mode::Unlocked ? "unlocked waits" : "locked waits";
}

int failures = 0;

void Expect(Mode mode, bool condition, const std::string& what) {
    if (condition) return;
    std::fprintf(stderr, "FAIL (%s): %s\n", Name(mode), what.c_str());
    ++failures;
}

constexpr std::uint64_t EarlierSerials = 40;

struct Entry {
    std::uint64_t serial = 0;
    bool held = false;
    bool done = false;
};

struct MockDevice {
    std::uintptr_t next = 1;
    std::thread::id owner;
    std::vector<Entry> queue;
    std::uint64_t submitted = EarlierSerials;
    std::uint64_t reached = EarlierSerials;
    std::uint64_t reads = 0;
    std::uint64_t waits = 0;
    std::uint64_t submits = 0;
    std::uint64_t made = 0;
    std::uint64_t destroyed = 0;
    std::uint64_t idleWaits = 0;
    std::vector<std::uint64_t> watched;
    bool failSubmit = false;
    bool lost = false;
    bool stopped = false;
};

MockDevice mock;
std::mutex mockLock;

bool Owner() {
    return std::this_thread::get_id() == mock.owner;
}

void CompleteUntil(const std::function<bool(const Entry&)>& reached) {
    for (auto& entry : mock.queue) {
        if (entry.done) continue;
        if (entry.held) return;
        entry.done = true;
        mock.reached = entry.serial;
        if (reached(entry)) return;
    }
}

void Complete(std::size_t count) {
    std::lock_guard lock(mockLock);
    std::size_t remaining = count;
    CompleteUntil([&](const Entry&) { return --remaining == 0; });
}

void CompleteAll() {
    Complete(std::numeric_limits<std::size_t>::max());
}

void ReleaseHeld() {
    std::lock_guard lock(mockLock);
    for (auto& entry : mock.queue) entry.held = false;
}

void SubmitElsewhere() {
    std::lock_guard lock(mockLock);
    mock.queue.push_back({++mock.submitted, false, false});
}

bool MakeList(VkDevice, VkCommandBuffer& commands) {
    commands = reinterpret_cast<VkCommandBuffer>(mock.next++);
    ++mock.made;
    return true;
}

bool DestroyList(VkCommandBuffer) {
    ++mock.destroyed;
    return true;
}

bool SubmitLists(VkQueue, std::span<const VkCommandBuffer> lists, std::span<const Metal::SubmitPoint> waits, std::span<const Metal::SubmitPoint> signals, Metal::QueueSerial& serial) {
    std::lock_guard lock(mockLock);
    if (mock.failSubmit || mock.lost) throw std::runtime_error("injected submit failure");
    if (lists.empty() || !signals.empty()) throw std::logic_error("a batch was submitted without a list or with a signal");
    ++mock.submits;
    serial = {++mock.submitted};
    mock.queue.push_back({serial.value, !waits.empty(), false});
    return true;
}

bool Reached(VkQueue, Metal::QueueSerial& serial) {
    std::lock_guard lock(mockLock);
    if (Owner()) ++mock.reads;
    serial = {mock.reached};
    return true;
}

bool Watch(VkQueue, Metal::QueueSerial serial, std::uint64_t, Metal::QueueWait& outcome) {
    {
        std::lock_guard lock(mockLock);
        if (mock.watched.empty() || mock.watched.back() != serial.value) mock.watched.push_back(serial.value);
        outcome = mock.reached >= serial.value ? Metal::QueueWait::Reached : mock.lost ? Metal::QueueWait::Lost : Metal::QueueWait::TimedOut;
    }
    if (outcome == Metal::QueueWait::TimedOut) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return true;
}

bool Wait(VkQueue, Metal::QueueSerial serial, std::uint64_t timeout, Metal::QueueWait& outcome) {
    if (!Owner()) throw std::logic_error("another thread than the recording one asks the loop guard");
    std::lock_guard lock(mockLock);
    if (serial.value > mock.submitted) throw std::logic_error("a wait names a serial that was not submitted");
    if (timeout != 0) {
        ++mock.waits;
        if (!mock.lost && mock.reached < serial.value) CompleteUntil([&](const Entry& entry) { return entry.serial >= serial.value; });
    }
    if (mock.reached >= serial.value) outcome = mock.stopped ? Metal::QueueWait::Lost : Metal::QueueWait::Reached;
    else outcome = mock.lost ? Metal::QueueWait::Lost : Metal::QueueWait::TimedOut;
    return true;
}

bool Idle(VkQueue, Metal::QueueWait& outcome) {
    std::lock_guard lock(mockLock);
    ++mock.idleWaits;
    outcome = mock.lost ? Metal::QueueWait::Lost : Metal::QueueWait::Reached;
    return true;
}

bool Lost(VkQueue, bool& lost) {
    std::lock_guard lock(mockLock);
    lost = mock.lost;
    return true;
}

const Metal::TestHooks SubmitHooks{
    .makeCommandList = MakeList,
    .destroyCommandList = DestroyList,
    .submitLists = SubmitLists,
    .reachedSerial = Reached,
    .waitForSerial = Wait,
    .watchSerial = Watch,
    .waitUntilIdle = Idle,
    .queueLost = Lost,
};

VKAPI_ATTR void VKAPI_CALL mockCmdUpdateBuffer(VkCommandBuffer, VkBuffer, VkDeviceSize, VkDeviceSize, const void*) {}
VKAPI_ATTR void VKAPI_CALL mockCmdPipelineBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, std::uint32_t, const VkMemoryBarrier*, std::uint32_t, const VkBufferMemoryBarrier*, std::uint32_t, const VkImageMemoryBarrier*) {}
VKAPI_ATTR void VKAPI_CALL mockCmdBeginQuery(VkCommandBuffer, VkQueryPool, std::uint32_t, VkQueryControlFlags) {}
VKAPI_ATTR void VKAPI_CALL mockCmdEndQuery(VkCommandBuffer, VkQueryPool, std::uint32_t) {}
VKAPI_ATTR void VKAPI_CALL mockCmdResetQueryPool(VkCommandBuffer, VkQueryPool, std::uint32_t, std::uint32_t) {}
VKAPI_ATTR void VKAPI_CALL mockCmdCopyQueryPoolResults(VkCommandBuffer, VkQueryPool, std::uint32_t, std::uint32_t, VkBuffer, VkDeviceSize, VkDeviceSize, VkQueryResultFlags) {}
VKAPI_ATTR void VKAPI_CALL mockCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline) {}
VKAPI_ATTR void VKAPI_CALL mockCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, std::uint32_t, std::uint32_t, const void*) {}
VKAPI_ATTR void VKAPI_CALL mockCmdDispatch(VkCommandBuffer, std::uint32_t, std::uint32_t, std::uint32_t) {}

PFN_vkVoidFunction VKAPI_CALL mockProc(VkDevice, const char* name) {
    static const std::map<std::string_view, PFN_vkVoidFunction> table{
        {"vkCmdUpdateBuffer", reinterpret_cast<PFN_vkVoidFunction>(mockCmdUpdateBuffer)},
        {"vkCmdPipelineBarrier", reinterpret_cast<PFN_vkVoidFunction>(mockCmdPipelineBarrier)},
        {"vkCmdBeginQuery", reinterpret_cast<PFN_vkVoidFunction>(mockCmdBeginQuery)},
        {"vkCmdEndQuery", reinterpret_cast<PFN_vkVoidFunction>(mockCmdEndQuery)},
        {"vkCmdResetQueryPool", reinterpret_cast<PFN_vkVoidFunction>(mockCmdResetQueryPool)},
        {"vkCmdCopyQueryPoolResults", reinterpret_cast<PFN_vkVoidFunction>(mockCmdCopyQueryPoolResults)},
        {"vkCmdBindPipeline", reinterpret_cast<PFN_vkVoidFunction>(mockCmdBindPipeline)},
        {"vkCmdPushConstants", reinterpret_cast<PFN_vkVoidFunction>(mockCmdPushConstants)},
        {"vkCmdDispatch", reinterpret_cast<PFN_vkVoidFunction>(mockCmdDispatch)},
    };
    const auto it = table.find(name);
    return it == table.end() ? nullptr : it->second;
}

Context mockContext() {
    Context context{};
    context.device = reinterpret_cast<VkDevice>(mock.next++);
    context.queue = reinterpret_cast<VkQueue>(mock.next++);
    context.deviceProc = mockProc;
    return context;
}

std::array<std::byte, 0x20000> memory{};

std::uint64_t Address(int index) {
    return reinterpret_cast<std::uint64_t>(memory.data()) + 0x100u * static_cast<std::uint64_t>(index);
}

constexpr std::size_t Length = 0x100;

void Batch(Recorder& recorder, int index, bool hold = false) {
    recorder.NotePendingWrite(Address(index), Length);
    if (hold) recorder.HoldNextSubmit(reinterpret_cast<VkSemaphore>(std::uintptr_t{0xfeed}), 1);
    recorder.Submit();
}

bool Settled(const Recorder& recorder, int index) {
    return recorder.PendingWriteSettled(Address(index), Length);
}

void Begin() {
    mock = MockDevice{};
    mock.owner = std::this_thread::get_id();
}

std::unique_ptr<Recorder> Make(Mode mode) {
    auto recorder = std::make_unique<Recorder>(mockContext(), mode == Mode::Unlocked);
    Expect(mode, recorder->HasTimeline() == (mode == Mode::Unlocked), "the recorder's unlocked waits do not match its configuration");
    return recorder;
}

void ExpectNoLeaks(Mode mode) {
    Expect(mode, mock.made == mock.destroyed, "a command list outlived the recorder");
}

std::string Count(std::uint64_t value) {
    return std::to_string(value);
}

void Configuration(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        for (int index = 0; index < 20; ++index) {
            Batch(*recorder, index);
            if (index % 4 == 1) SubmitElsewhere();
            if (index % 3 == 2) CompleteAll();
            recorder->Reap();
        }
        recorder->Sync();
        Expect(mode, recorder->Idle() && recorder->Submissions() == 20 && mock.submits == 20, "twenty batches were not all submitted and completed");
    }
    ExpectNoLeaks(mode);
}

void ReapCost(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        for (int index = 0; index < 8; ++index) Batch(*recorder, index);
        Complete(4);
        mock.reads = 0;
        Expect(mode, !recorder->Reap() && recorder->InFlightBatches() == 4, "a reap with four of eight batches complete did not retire exactly four");
        Expect(mode, mock.reads == 1, "a reap read the queue " + Count(mock.reads) + " times, not once");
        CompleteAll();
        mock.reads = 0;
        Expect(mode, Settled(*recorder, 7) && Settled(*recorder, 4) && Settled(*recorder, 5) && Settled(*recorder, 7), "completed batches are not settled");
        Expect(mode, mock.reads == 1, "the settled queries read the queue " + Count(mock.reads) + " times, not once for all four");
        mock.reads = 0;
        Expect(mode, recorder->Reap() && recorder->Idle(), "a reap with every batch complete did not retire them all");
        Expect(mode, recorder->Reap() && mock.reads == 0, "a reap after a read that covered every batch read the queue again");
    }
    ExpectNoLeaks(mode);
}

void OtherSubmissionsDoNotCount(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        for (int index = 0; index < 3; ++index) SubmitElsewhere();
        Batch(*recorder, 0);
        for (int index = 0; index < 3; ++index) SubmitElsewhere();
        Batch(*recorder, 1);
        Complete(3);
        Expect(mode, !recorder->Reap() && !Settled(*recorder, 0) && recorder->InFlightBatches() == 2, "submissions made elsewhere completed the first batch");
        Complete(1);
        Expect(mode, Settled(*recorder, 0) && !Settled(*recorder, 1), "the first batch did not complete alone");
        Complete(3);
        Expect(mode, !recorder->Reap() && !Settled(*recorder, 1) && recorder->InFlightBatches() == 1, "submissions made elsewhere completed the second batch");
        if (mode == Mode::Unlocked) {
            recorder->WaitSerial(1);
            Expect(mode, !Settled(*recorder, 1), "a wait for a finished batch waited for a later one");
            Expect(mode, !recorder->WaitSerialFor(2, 0), "a batch that did not complete counted as reached");
            recorder->WaitSerial(2);
            Expect(mode, Settled(*recorder, 1), "a wait for the second batch returned before it completed");
            bool refused = false;
            try {
                recorder->WaitSerial(3);
            } catch (const std::logic_error&) {
                refused = true;
            }
            Expect(mode, refused, "a wait for a batch that was never submitted was accepted");
        }
        recorder->Sync();
        Expect(mode, recorder->Idle(), "a sync left batches in flight");
    }
    ExpectNoLeaks(mode);
}

void HeldFirstBatch(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        Batch(*recorder, 0, true);
        Batch(*recorder, 1);
        Batch(*recorder, 2);
        CompleteAll();
        Expect(mode, recorder->SubmitHeld(), "a held batch does not count as held");
        Expect(mode, !recorder->Reap() && recorder->InFlightBatches() == 3, "a reap retired a batch behind a held submission");
        Expect(mode, !Settled(*recorder, 0) && !Settled(*recorder, 1) && !Settled(*recorder, 2), "a batch behind a held submission counted as settled");
        Expect(mode, recorder->UnsignaledBatches() == 3, "batches behind a held submission were not all unfinished");
        const auto info = recorder->DescribePendingWrite(Address(2), Length);
        Expect(mode, info.has_value() && !info->signaled && info->serial == 3, "the newest batch behind a held submission described as finished");
        ReleaseHeld();
        CompleteAll();
        Expect(mode, !recorder->SubmitHeld() && Settled(*recorder, 0) && Settled(*recorder, 2) && recorder->UnsignaledBatches() == 0, "released batches are not settled");
        const auto done = recorder->DescribePendingWrite(Address(1), Length);
        Expect(mode, done.has_value() && done->signaled, "a completed batch described as unfinished");
        Expect(mode, recorder->Reap() && recorder->Idle(), "a reap did not retire the released batches");
        Expect(mode, !recorder->DescribePendingWrite(Address(1), Length).has_value(), "a retired batch still describes a pending write");
    }
    ExpectNoLeaks(mode);
}

void UnlockedWaits() {
    const auto mode = Mode::Unlocked;
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        for (int index = 0; index < 5; ++index) {
            Batch(*recorder, index, index == 3);
            SubmitElsewhere();
        }
        recorder->WaitSerial(2);
        recorder->FinishUpTo(2);
        Expect(mode, recorder->InFlightBatches() == 3 && mock.waits == 1, "a wait for batch 2 and the completions up to it left " + Count(recorder->InFlightBatches()) + " batches in flight after " + Count(mock.waits) + " waits");
        Expect(mode, Settled(*recorder, 0) && Settled(*recorder, 1) && !Settled(*recorder, 3), "the completions up to batch 2 changed what is settled beyond it");
        mock.waits = 0;
        recorder->SyncThrough(Address(2), Length, true);
        Expect(mode, recorder->InFlightBatches() == 2 && mock.waits == 1, "a sync through batch 3 left " + Count(recorder->InFlightBatches()) + " batches in flight after " + Count(mock.waits) + " waits");
        ReleaseHeld();
        recorder->Sync();
        Expect(mode, recorder->Idle(), "a sync left batches in flight");
    }
    ExpectNoLeaks(mode);
}

void LockedSyncThrough(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        for (int index = 0; index < 4; ++index) Batch(*recorder, index, index == 3);
        recorder->SyncThrough(Address(1), Length, false);
        Expect(mode, recorder->InFlightBatches() == 2, "a sync through batch 2 left " + Count(recorder->InFlightBatches()) + " batches in flight");
        Expect(mode, !Settled(*recorder, 2) && !Settled(*recorder, 3), "a sync through batch 2 completed the batches beyond it");
        CompleteAll();
        Expect(mode, Settled(*recorder, 2) && !Settled(*recorder, 3), "the batch ahead of a held submission is not settled after the sync");
        ReleaseHeld();
        recorder->Sync();
        Expect(mode, recorder->Idle(), "a sync left batches in flight");
    }
    ExpectNoLeaks(mode);
}

void SubmitFailure(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        Batch(*recorder, 0);
        mock.failSubmit = true;
        bool failed = false;
        try {
            Batch(*recorder, 1);
        } catch (const std::exception& error) {
            failed = std::string_view(error.what()) == "injected submit failure";
        }
        Expect(mode, failed && mock.idleWaits == 0, "a failed submission did not report its failure, or settled a queue that is not lost");
        Expect(mode, !recorder->Recording() && recorder->Submissions() == 1 && recorder->InFlightBatches() == 1 && mock.submits == 1, "a failed submission changed the batches in flight");
        mock.failSubmit = false;
        Batch(*recorder, 2);
        CompleteAll();
        Expect(mode, Settled(*recorder, 0) && Settled(*recorder, 2) && recorder->Submissions() == 2 && recorder->Reap() && recorder->Idle(), "the batches around a failed submission did not complete");
    }
    ExpectNoLeaks(mode);
}

void LostQueue(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        Batch(*recorder, 0);
        Batch(*recorder, 1);
        Batch(*recorder, 2);
        Complete(1);
        {
            std::lock_guard lock(mockLock);
            mock.lost = true;
        }
        Expect(mode, !recorder->Reap() && recorder->InFlightBatches() == 2, "a reap on a lost queue did not retire exactly the batch that completed");
        const auto reportsLoss = [&](const std::function<void()>& call) {
            try {
                call();
            } catch (const std::exception& error) {
                return std::string_view(error.what()) == "waiting for a recorded batch: the device is lost: a test hook reports the queue as lost";
            }
            return false;
        };
        Expect(mode, reportsLoss([&] { recorder->Sync(); }), "a sync on a lost queue did not report the loss");
        Expect(mode, mock.idleWaits == 1, "a lost batch was released without waiting for the queue");
        Expect(mode, recorder->InFlightBatches() == 1 && !Settled(*recorder, 2), "a sync on a lost queue left " + Count(recorder->InFlightBatches()) + " batches in flight, not one");
        if (mode == Mode::Unlocked) Expect(mode, reportsLoss([&] { recorder->WaitSerial(2); }), "a later wait for a batch the lost queue dropped did not report the loss");
        bool refused = false;
        try {
            Batch(*recorder, 3);
        } catch (const std::runtime_error&) {
            refused = true;
        }
        Expect(mode, refused && mock.idleWaits == 2 && !recorder->Recording(), "a submission to a lost queue was accepted, or did not wait for the queue before its batch was released");
    }
    ExpectNoLeaks(mode);
}

void StoppedByTheLoopGuard(Mode mode) {
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        Batch(*recorder, 0);
        {
            std::lock_guard lock(mockLock);
            mock.stopped = true;
        }
        CompleteAll();
        Expect(mode, !recorder->Reap() && !Settled(*recorder, 0), "a batch counted as done after the loop guard stopped the device");
        {
            std::lock_guard lock(mockLock);
            mock.stopped = false;
        }
        Expect(mode, Settled(*recorder, 0) && recorder->Reap(), "the batch was not retired once its completion could be read");
    }
    ExpectNoLeaks(mode);
}

bool WatchedSoon(std::uint64_t serial) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        {
            std::lock_guard lock(mockLock);
            if (!mock.watched.empty() && mock.watched.back() == serial) return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

void WatcherFollowsTheBatches() {
    const auto mode = Mode::Unlocked;
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        Batch(*recorder, 0);
        SubmitElsewhere();
        SubmitElsewhere();
        Batch(*recorder, 1);
        Expect(mode, WatchedSoon(EarlierSerials + 1), "the watcher does not wait for the first batch");
        {
            std::lock_guard lock(mockLock);
            mock.stopped = true;
        }
        Complete(1);
        Expect(mode, WatchedSoon(EarlierSerials + 4), "the watcher did not go on to the second batch after the loop guard stopped the device");
        {
            std::lock_guard lock(mockLock);
            mock.stopped = false;
            Expect(mode, mock.watched == std::vector<std::uint64_t>{EarlierSerials + 1, EarlierSerials + 4}, "the watcher waited for submissions made elsewhere");
        }
        recorder->Sync();
        Batch(*recorder, 2);
        Expect(mode, WatchedSoon(EarlierSerials + 5), "the watcher does not follow a batch submitted after it was idle");
        recorder->Sync();
    }
    ExpectNoLeaks(mode);
}

std::vector<std::string> Walk(Mode mode) {
    std::vector<std::string> trace;
    Begin();
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    {
        const auto recorder = Make(mode);
        std::uint32_t state = 20260101;
        const auto next = [&](std::uint32_t bound) {
            state = state * 1664525u + 1013904223u;
            return (state >> 16) % bound;
        };
        int submitted = 0;
        for (int step = 0; step < 400; ++step) {
            std::string line;
            switch (next(8)) {
            case 0:
            case 1:
            case 2:
                if (submitted < 120) Batch(*recorder, submitted++, next(5) == 0);
                if (next(3) == 0) SubmitElsewhere();
                line = "submit";
                break;
            case 3:
            case 4:
                Complete(1 + next(3));
                line = "complete";
                break;
            case 5:
                ReleaseHeld();
                line = "release";
                break;
            case 6:
                line = std::string("reap ") + (recorder->Reap() ? "idle" : "busy");
                break;
            default:
                if (next(4) == 0) {
                    ReleaseHeld();
                    recorder->Sync();
                    line = "sync";
                } else {
                    line = "skip";
                }
                break;
            }
            line += " flight=" + std::to_string(recorder->InFlightBatches()) + " unsignaled=" + std::to_string(recorder->UnsignaledBatches()) + " settled=";
            for (int index = std::max(0, submitted - 12); index < submitted; ++index) line += Settled(*recorder, index) ? '1' : '0';
            trace.push_back(line);
        }
        ReleaseHeld();
        recorder->Sync();
        Expect(mode, recorder->Idle(), "the walk left batches in flight");
    }
    ExpectNoLeaks(mode);
    return trace;
}

void WalksAgree() {
    const auto reference = Walk(Mode::Locked);
    const auto trace = Walk(Mode::Unlocked);
    std::size_t step = 0;
    while (step < trace.size() && step < reference.size() && trace[step] == reference[step]) ++step;
    Expect(Mode::Unlocked, step == reference.size() && trace.size() == reference.size(), "the walk of random submissions and completions diverged at step " + std::to_string(step));
}

}

extern "C" const AgcDriver::Metal::TestHooks* aps5_metal_test_hooks() {
    return MockBufferHooks<nullptr>();
}

int main() {
    const MockNativeProcScope natives(mockProc);
    try {
        const SubmitObserverScope observed(SubmitHooks);
        for (const auto mode : Modes) {
            Configuration(mode);
            ReapCost(mode);
            OtherSubmissionsDoNotCount(mode);
            HeldFirstBatch(mode);
            LockedSyncThrough(mode);
            SubmitFailure(mode);
            LostQueue(mode);
            StoppedByTheLoopGuard(mode);
        }
        UnlockedWaits();
        WatcherFollowsTheBatches();
        WalksAgree();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    if (failures != 0) {
        std::fprintf(stderr, "%d recorder batch serial checks failed\n", failures);
        return 1;
    }
    std::printf("recorder batch serial tests passed\n");
    return 0;
}
