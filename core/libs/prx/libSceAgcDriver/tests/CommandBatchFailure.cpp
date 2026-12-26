#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestWorkMark.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/PerformanceTimer.hpp"
#include "AllocationFailure.hpp"
#include "CommandBatchFailure.hpp"
#include "MetalBufferDouble.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <stdexcept>
#include <exception>
#include <memory>
#include <mutex>
#include <new>
#include <string>

namespace {

using namespace AgcDriver::Graphics;
using AgcDriver::Tests::SetAllocationFailureCountdown;

enum class Fault { None, Timing, List, Submit, Stall, Lost };

constexpr unsigned StallTimeouts = 2;

namespace Metal = AgcDriver::Metal;

struct Probe {
    bool native = false;
    Fault fault = Fault::None;
    Metal::QueueSerial serial;
    bool pending = false;
    unsigned made = 0;
    unsigned submitted = 0;
    unsigned queries = 0;
    unsigned idleWaits = 0;
    unsigned serialWaits = 0;
    unsigned timeouts = 0;
    unsigned premature = 0;
    unsigned freed = 0;
};

Probe probe;

bool MakeList(VkDevice device, VkCommandBuffer& commands) {
    if (probe.fault == Fault::List) throw std::runtime_error("injected list failure");
    const ObservedSubmitGuard real;
    commands = probe.native ? Metal::MakeCommandList(device) : reinterpret_cast<VkCommandBuffer>(std::uintptr_t{4});
    ++probe.made;
    return true;
}

bool DestroyList(VkCommandBuffer commands) {
    const ObservedSubmitGuard real;
    if (probe.pending) ++probe.premature;
    ++probe.freed;
    if (probe.native) Metal::DestroyCommandList(commands);
    return true;
}

bool SubmitList(VkQueue queue, std::span<const VkCommandBuffer> lists, std::span<const Metal::SubmitPoint> waits, std::span<const Metal::SubmitPoint> signals, Metal::QueueSerial& serial) {
    if (probe.fault == Fault::Submit) throw std::runtime_error("injected submit failure");
    const ObservedSubmitGuard real;
    serial = probe.native ? Metal::SubmitLists(queue, lists, waits, signals) : Metal::QueueSerial{41u + probe.submitted};
    ++probe.submitted;
    probe.serial = serial;
    probe.pending = true;
    if (probe.fault == Fault::Timing) SetAllocationFailureCountdown(0);
    return true;
}

bool Reached(VkQueue queue, Metal::QueueSerial& serial) {
    const ObservedSubmitGuard real;
    ++probe.queries;
    serial = probe.native ? Metal::ReachedSerial(queue) : Metal::QueueSerial{probe.serial.value - (probe.pending ? 1u : 0u)};
    if (serial >= probe.serial) probe.pending = false;
    return true;
}

bool WaitSerial(VkQueue queue, Metal::QueueSerial serial, std::uint64_t timeout, Metal::QueueWait& outcome) {
    const ObservedSubmitGuard real;
    ++probe.serialWaits;
    if (serial != probe.serial) throw std::logic_error("the batch waited for a serial it did not get");
    if (probe.fault == Fault::Stall && probe.timeouts < StallTimeouts) {
        ++probe.timeouts;
        outcome = Metal::QueueWait::TimedOut;
        return true;
    }
    outcome = probe.native ? Metal::WaitForSerial(queue, serial, timeout) : probe.fault == Fault::Lost ? Metal::QueueWait::Lost : Metal::QueueWait::Reached;
    if (outcome != Metal::QueueWait::TimedOut) probe.pending = false;
    return true;
}

bool WaitIdle(VkQueue queue, Metal::QueueWait& outcome) {
    const ObservedSubmitGuard real;
    ++probe.idleWaits;
    outcome = probe.native ? Metal::WaitUntilIdle(queue) : Metal::QueueWait::Reached;
    probe.pending = false;
    return true;
}

const Metal::TestHooks& Observer() {
    static const Metal::TestHooks hooks{
        .makeCommandList = &MakeList,
        .destroyCommandList = &DestroyList,
        .submitLists = &SubmitList,
        .reachedSerial = &Reached,
        .waitForSerial = &WaitSerial,
        .waitUntilIdle = &WaitIdle,
    };
    return hooks;
}

bool RunCase(const Context& original, Fault fault, bool wait, bool native) {
    probe = {};
    probe.native = native;
    probe.fault = fault;
    const auto& context = original;
    std::unique_ptr<Buffer> output;
    constexpr std::size_t bytes = 256;
    constexpr std::uint32_t pattern = 0x5a3c71e9u;
    if (native) {
        output = std::make_unique<Buffer>(context, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        std::memset(output->Bytes().data(), 0, bytes);
    }
    bool allocationFailed = false;
    bool apiFailed = false;
    bool waitFailed = false;
    const auto stallsBefore = CommandBatchWaitStalls();
    {
        AgcDriver::FrameTiming frame(1, true);
        AgcDriver::PerformanceContext timing(&frame);
        try {
            CommandBatch batch(context);
            if (output) {
                Metal::FillBuffer(batch.Handle(), output->Handle(), 0, bytes, pattern);
                RecordMemoryBarrier(context, batch.Handle(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
            }
            try {
                batch.Submit();
            } catch (const std::bad_alloc&) {
                if (!wait) throw;
                allocationFailed = true;
            }
            SetAllocationFailureCountdown(-1);
            if (wait && probe.submitted != 0) {
                try {
                    batch.Wait();
                } catch (const std::exception&) {
                    waitFailed = true;
                }
            }
        } catch (const std::bad_alloc&) {
            allocationFailed = true;
        } catch (const std::runtime_error& error) {
            apiFailed = std::string(error.what()).find(fault == Fault::List ? "injected list failure" : "injected submit failure") != std::string::npos;
        }
        SetAllocationFailureCountdown(-1);
    }
    bool pixels = true;
    if (output && probe.submitted != 0) {
        output->Invalidate();
        const auto* words = reinterpret_cast<const std::uint32_t*>(output->Bytes().data());
        pixels = std::all_of(words, words + bytes / sizeof(*words), [](auto word) { return word == pattern; });
    }
    const bool rejected = fault == Fault::List || fault == Fault::Submit;
    const bool stall = fault == Fault::Stall;
    const auto stallsAfter = CommandBatchWaitStalls();
    const auto stalledWaits = stallsAfter.waits - stallsBefore.waits;
    const auto stalledSlices = stallsAfter.slices - stallsBefore.slices;
    const bool counted = stall ? stalledWaits == 1 && stalledSlices == StallTimeouts : stalledWaits == 0 && stalledSlices == 0;
    const bool complete = rejected ? probe.queries == 0 && probe.idleWaits == 0 && probe.serialWaits == 0 : wait ? probe.serialWaits == (stall ? StallTimeouts + 1 : 1u) : probe.queries == 1;
    const bool passed = allocationFailed == (fault == Fault::Timing) && apiFailed == rejected && waitFailed == (fault == Fault::Lost) && !probe.pending && probe.submitted == (rejected ? 0u : 1u) && probe.premature == 0 && probe.made == (fault == Fault::List ? 0u : 1u) && probe.freed == probe.made && complete && counted && pixels;
    std::printf("command batch fault=%u wait=%u allocation failed=%u submitted=%u premature=%u queries=%u idle waits=%u serial waits=%u readbacks=%u correct=%u wait failed=%u stalled waits=%llu stalled slices=%llu\n", static_cast<unsigned>(fault), wait, allocationFailed, probe.submitted, probe.premature, probe.queries, probe.idleWaits, probe.serialWaits, output && probe.submitted != 0 ? 1u : 0u, pixels, waitFailed, static_cast<unsigned long long>(stalledWaits), static_cast<unsigned long long>(stalledSlices));
    return passed;
}

bool RunMarkCases(const Context& original) {
    namespace Mark = AgcDriver::Graphics::GuestWorkMark;
    unsigned failures = 0;
    const auto expect = [&](bool condition, const char* what) {
        if (!condition) {
            std::fprintf(stderr, "guest work mark: %s\n", what);
            ++failures;
        }
    };
    const void* const handle = reinterpret_cast<const void*>(std::uintptr_t{4});
    const auto start = [&](Fault fault) {
        probe = {};
        probe.fault = fault;
        while (Mark::Count() != 0) Mark::Forget(handle);
        return original;
    };
    {
        const auto context = start(Fault::None);
        CommandBatch batch(context);
        NoteGuestWorkOnCommandBuffer(batch.Handle());
        expect(Mark::Count() == 1, "the mark was not recorded");
        batch.Submit();
        expect(Mark::Count() == 0, "a successful submit left the mark");
        batch.Wait();
    }
    {
        const auto context = start(Fault::None);
        { CommandBatch first(context); NoteGuestWorkOnCommandBuffer(first.Handle()); first.SubmitAndWait(); }
        CommandBatch second(context);
        expect(second.Handle() == handle, "the fake did not hand out the same handle");
        expect(!Mark::Take(second.Handle()), "a later batch with the same handle carried the earlier mark");
    }
    {
        const auto context = start(Fault::Submit);
        try {
            CommandBatch batch(context);
            NoteGuestWorkOnCommandBuffer(batch.Handle());
            batch.Submit();
            expect(false, "the injected submit failure did not throw");
        } catch (const std::runtime_error&) {
        }
        expect(Mark::Count() == 0, "a released batch whose submit failed left its mark");
        expect(!Mark::Take(handle), "a failed batch's mark can be taken by the next batch");
    }
    {
        const auto context = start(Fault::None);
        { CommandBatch batch(context); NoteGuestWorkOnCommandBuffer(batch.Handle()); }
        expect(Mark::Count() == 0, "an abandoned batch left its mark");
    }
    {
        const auto context = start(Fault::None);
        { CommandBatch a(context); NoteGuestWorkOnCommandBuffer(a.Handle()); a.SubmitAndWait(); }
        { CommandBatch b(context); NoteGuestWorkOnCommandBuffer(b.Handle()); expect(Mark::Count() == 1, "the second recording was not marked"); b.SubmitAndWait(); }
        expect(Mark::Count() == 0, "a mark outlived its submit");
    }
    return failures == 0;
}

}

void AgcDriver::Tests::RunCommandBatchFailureTests(const AgcDriver::Graphics::Context& context, bool native) {
    const SubmitObserverScope observed(Observer());
    unsigned failures = 0;
    std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
    for (const auto fault : {Fault::Timing, Fault::None}) {
        for (const auto wait : {false, true}) if (!RunCase(context, fault, wait, native)) ++failures;
    }
    for (const auto fault : {Fault::List, Fault::Submit}) if (!RunCase(context, fault, false, native)) ++failures;
    if (!RunCase(context, Fault::Stall, true, native)) ++failures;
    if (!native && !RunCase(context, Fault::Lost, true, native)) ++failures;
    if (!native && !RunMarkCases(context)) ++failures;
    Require(failures == 0, "command batch failure handling released pending work or lost its submission state");
}
