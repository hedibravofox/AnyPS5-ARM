#include "prx/libSceJobManager/Export.cpp"
#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver/Queues/SubmissionRing.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceJobManager/libSceJobManager.hpp"
#include "prx/libSceAgcDriver/libSceAgcDriver.hpp"
#include "prx/libSceAgc/libSceAgc.hpp"
#include "SceTypes.hpp"
#include "prx/libSceAgcDriver/tests/execution/VulkanTestDevice.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <arm_acle.h>
#include <condition_variable>
#include <cxxabi.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <mutex>
#include <pthread.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>


namespace {

template <typename Tag, auto Member>
struct Reveal {
    friend constexpr auto Access(Tag) { return Member; }
};

struct Outstanding { friend constexpr auto Access(Outstanding); };
struct Pending { friend constexpr auto Access(Pending); };
struct Active { friend constexpr auto Access(Active); };
struct Available { friend constexpr auto Access(Available); };
struct SequenceError { friend constexpr auto Access(SequenceError); };
struct Cursor { friend constexpr auto Access(Cursor); };
struct CompletionLabel { friend constexpr auto Access(CompletionLabel); };
template struct Reveal<Outstanding, &Sequence::outstanding>;
template struct Reveal<Pending, &Sequence::pendingCompute>;
template struct Reveal<Active, &Sequence::activeCompute>;
template struct Reveal<Available, &Sequence::availableCompute>;
template struct Reveal<SequenceError, &Sequence::error>;
template struct Reveal<Cursor, &Sequence::cursor>;
template struct Reveal<CompletionLabel, &Sequence::label>;

std::atomic<const char*> currentCase{"none"};
std::atomic<const char*> currentStep{"none"};
std::atomic<Manager*> currentManager{nullptr};
std::atomic<const std::uint32_t*> currentGate{nullptr};

void Step(const char* step) {
    currentStep.store(step);
}

std::string FrameText(std::uintptr_t address) {
    Dl_info info{};
    char text[64];
    if (dladdr(reinterpret_cast<void*>(address), &info) == 0 || info.dli_fname == nullptr) {
        std::snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(address));
        return text;
    }
    const char* file = std::strrchr(info.dli_fname, '/');
    std::snprintf(text, sizeof(text), "+0x%llx ", static_cast<unsigned long long>(address - reinterpret_cast<std::uintptr_t>(info.dli_fbase)));
    std::string result = std::string(file != nullptr ? file + 1 : info.dli_fname) + text;
    if (info.dli_sname == nullptr) return result;
    int status = 0;
    char* readable = abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status);
    result += std::string(readable != nullptr ? readable : info.dli_sname).substr(0, 160);
    std::free(readable);
    return result;
}

std::vector<std::uintptr_t> ThreadFrames(thread_act_t thread) {
    constexpr std::size_t maximum = 48;
    std::vector<std::uintptr_t> frames;
    frames.reserve(maximum);
    if (thread_suspend(thread) != KERN_SUCCESS) return frames;
    arm_thread_state64_t state{};
    mach_msg_type_number_t size = ARM_THREAD_STATE64_COUNT;
    if (thread_get_state(thread, ARM_THREAD_STATE64, reinterpret_cast<thread_state_t>(&state), &size) == KERN_SUCCESS) {
        frames.push_back(arm_thread_state64_get_pc(state));
        std::uintptr_t frame = arm_thread_state64_get_fp(state);
        while (frames.size() < maximum && frame != 0 && (frame & 7) == 0) {
            std::array<std::uintptr_t, 2> link{};
            vm_size_t copied = 0;
            if (vm_read_overwrite(mach_task_self(), frame, sizeof(link), reinterpret_cast<vm_address_t>(link.data()), &copied) != KERN_SUCCESS) break;
            if (link[1] == 0) break;
            frames.push_back(link[1] & 0x7fffffffffffull);
            if (link[0] <= frame) break;
            frame = link[0];
        }
    }
    thread_resume(thread);
    return frames;
}

void ReportThreads() {
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS) {
        std::fprintf(stderr, "[hang] the threads cannot be listed\n");
        return;
    }
    for (mach_msg_type_number_t index = 0; index < count; ++index) {
        const pthread_t handle = pthread_from_mach_thread_np(threads[index]);
        if (handle != nullptr && pthread_equal(handle, pthread_self()) != 0) continue;
        char name[64] = "";
        if (handle != nullptr) pthread_getname_np(handle, name, sizeof(name));
        const auto frames = ThreadFrames(threads[index]);
        std::fprintf(stderr, "[hang] thread %u \"%s\"\n", index, name);
        for (const auto address : frames) std::fprintf(stderr, "[hang]   %s\n", FrameText(address).c_str());
    }
}

void ReportJobManager() {
    if (const auto* gate = currentGate.load(); gate != nullptr) std::fprintf(stderr, "[hang] gate %u\n", std::atomic_ref(*const_cast<std::uint32_t*>(gate)).load());
    Manager* manager = currentManager.load();
    if (manager == nullptr) {
        std::fprintf(stderr, "[hang] no job manager\n");
        return;
    }
    std::unique_lock guard(manager->lock, std::try_to_lock);
    std::fprintf(stderr, "[hang] job manager: lock %s, running %d, blocked waiters %u, sleeping workers %u of %u, wake tokens %u, pending invocations %llu\n", guard.owns_lock() ? "free" : "held", manager->running ? 1 : 0,
                 manager->blockedWaiters, manager->sleepingWorkers, manager->workerCount, manager->wakeTokens, static_cast<unsigned long long>(manager->pendingInvocations));
    for (const auto& slots : {manager->sequences, manager->computeSequences}) {
        for (SequenceSlot& slot : slots) {
            Sequence& sequence = slot.value;
            if (!sequence.open) continue;
            const Item* cursor = sequence.*Access(Cursor{});
            Label* label = sequence.*Access(CompletionLabel{});
            std::fprintf(stderr, "[hang] %s sequence on queue 0x%x: outstanding %u, pending %u, active %u, available %u, error 0x%x, at item type %d, label %p value 0x%llx\n", sequence.compute ? "compute" : "CPU", sequence.queue,
                         sequence.*Access(Outstanding{}), sequence.*Access(Pending{}), sequence.*Access(Active{}), sequence.*Access(Available{}), static_cast<unsigned>(sequence.*Access(SequenceError{})),
                         cursor != nullptr ? static_cast<int>(cursor->type) : -1, static_cast<void*>(label), label != nullptr ? static_cast<unsigned long long>(label->value) : 0ull);
        }
    }
}

void ReportDriver() {
    std::fprintf(stderr, "[hang] recorder: %llu completion labels pending, label waiting in the open batch %d\n", static_cast<unsigned long long>(AgcDriver::Graphics::Recorder::PendingCompletionLabels()),
                 AgcDriver::Graphics::Recorder::PendingLabelSince().has_value() ? 1 : 0);
    std::array<AgcDriver::AwaitedWait, 16> waits;
    const auto count = std::min(AgcDriverAwaitedWaits_nid_postfix(waits.data(), waits.size()), waits.size());
    for (std::size_t index = 0; index < count; ++index) {
        std::fprintf(stderr, "[hang] a queue waits at 0x%llx for 0x%llx, mask 0x%llx, function %u\n", static_cast<unsigned long long>(waits[index].address), static_cast<unsigned long long>(waits[index].reference),
                     static_cast<unsigned long long>(waits[index].mask), waits[index].function);
    }
    AgcDriver::DriverDetail::DumpSubmissionRings("job manager profiler test hangs");
    std::uint64_t accepted = 0;
    std::uint64_t completed = 0;
    AgcDriverSerialProgress_nid_postfix(&accepted, &completed);
    std::fprintf(stderr, "[hang] submissions: %llu accepted, finished up to %llu\n", static_cast<unsigned long long>(accepted), static_cast<unsigned long long>(completed));
    std::unique_lock guard(AgcDriver::GuestMemory::GpuMutex(), std::try_to_lock);
    if (!guard.owns_lock()) {
        std::fprintf(stderr, "[hang] the GPU mutex is held\n");
        return;
    }
    const auto* recorder = AgcDriver::Graphics::Recorder::Active();
    std::fprintf(stderr, "[hang] the GPU mutex is free, submitted GPU work still running: %s\n", recorder == nullptr ? "no recorder" : recorder->SubmittedWorkRunning() ? "yes" : "no");
}

class HangReport {
public:
    explicit HangReport(std::chrono::milliseconds limit) : thread([this, limit] { Watch(limit); }) {}
    ~HangReport() {
        {
            const std::lock_guard guard(mutex);
            finished = true;
        }
        changed.notify_all();
        thread.join();
    }
    HangReport(const HangReport&) = delete;
    HangReport& operator=(const HangReport&) = delete;

private:
    void Watch(std::chrono::milliseconds limit) {
        {
            std::unique_lock guard(mutex);
            if (changed.wait_for(guard, limit, [this] { return finished; })) return;
        }
        std::thread([] {
            std::this_thread::sleep_for(std::chrono::seconds(3));
            static constexpr char text[] = "[hang] the report itself did not finish\n";
            static_cast<void>(::write(STDERR_FILENO, text, sizeof(text) - 1));
            ::_exit(1);
        }).detach();
        std::fprintf(stderr, "[hang] not finished after %lld ms: case \"%s\", step \"%s\"\n", static_cast<long long>(limit.count()), currentCase.load(), currentStep.load());
        ReportThreads();
        ReportJobManager();
        ReportDriver();
        std::fprintf(stderr, "[hang] end of the report\n");
        std::fflush(stderr);
        ::_exit(1);
    }

    std::mutex mutex;
    std::condition_variable changed;
    bool finished = false;
    std::thread thread;
};

enum class Kind { Sequence, Job, Dispatch, Body };

struct Event {
    Kind kind;
    const char* name;
    std::uint16_t manager;
    std::uint16_t sequence;
    std::uint16_t dispatch;
    std::uint16_t value;
    std::uint16_t event;
    std::uint64_t entry;
    std::uint64_t argument;
};

std::mutex eventLock;
std::vector<Event> events;

void Check(bool condition, int line) {
    if (!condition) {
        std::fprintf(stderr, "job manager profiler check failed at line %d\n", line);
        std::abort();
    }
}

#define Require(value) Check((value), __LINE__)

void Record(Event event) {
    const std::lock_guard guard(eventLock);
    events.push_back(event);
}

std::vector<Event> Snapshot() {
    const std::lock_guard guard(eventLock);
    return events;
}

void Clear() {
    const std::lock_guard guard(eventLock);
    events.clear();
}

struct Fixture {
    alignas(256) std::array<std::uint8_t, 0x100000> memory{};
    alignas(64) std::array<std::uint8_t, 0x100> object{};
    ISequenceFactory* factory = nullptr;
    std::uint16_t id = 0;

    explicit Fixture(std::uint32_t workers = 1) {
        _ZN3sce3Job10JobManagerC1Ev(object.data());
        Require(_ZN3sce3Job10JobManager10initializeEPvmjjjmPKNS1_12ConfigParamsE(object.data(), memory.data(), memory.size(), workers, 2, 2, 0x122, nullptr) == 0);
        factory = _ZN3sce3Job10JobManager34getUnifiedSequenceFactoryInterfaceENS1_8PriorityE(object.data(), 0);
        id = static_cast<std::uint16_t>(__crc32cd(0, reinterpret_cast<std::uintptr_t>(memory.data())) >> 16);
        Clear();
    }

    void Stop() {
        Require(_ZN3sce3Job10JobManager8shutdownEv(object.data()) == 0);
    }

    ISequence* Create(const char* name, bool compute = false) {
        ISequence* sequence = nullptr;
        if (compute) Require(factory->CreateCompute(&sequence, 16, 8, 8, 4, name) == 0);
        else Require(factory->Create(&sequence, 16, 8, 8, 4, name) == 0);
        return sequence;
    }
};

struct Context {
    std::atomic<bool> entered{false};
    std::atomic<std::uint32_t> calls{0};
    std::atomic<bool> released{true};
};

void APS5_VABI Job(void* argument, std::uint32_t index) {
    Record({Kind::Body, nullptr, 0, 0, 0, static_cast<std::uint16_t>(index), 0, 0, reinterpret_cast<std::uint64_t>(argument)});
    auto& context = *static_cast<Context*>(argument);
    ++context.calls;
    context.entered.store(true);
    while (!context.released.load()) std::this_thread::yield();
}

void Await(const std::atomic<bool>& flag) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!flag.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    Require(flag.load());
}

struct Reader {
    std::vector<Event> records = Snapshot();
    std::size_t next = 0;
    std::uint16_t manager;

    explicit Reader(std::uint16_t id) : manager(id) {}

    Event Take(Kind kind) {
        Require(next < records.size());
        const Event result = records[next++];
        Require(result.kind == kind);
        if (kind != Kind::Body) Require(result.manager == manager);
        return result;
    }

    void Sequence(const char* name, std::uint16_t id, std::uint16_t event) {
        const Event result = Take(Kind::Sequence);
        Require(result.name == name && result.sequence == id && result.event == event);
    }

    std::uint16_t Dispatch(const char* name, Context& context, std::uint16_t count, std::uint16_t sequence = 0) {
        std::uint16_t dispatch = 0;
        for (std::uint16_t index = 0; index < count; ++index) {
            const Event begin = Take(Kind::Job);
            if (index == 0) dispatch = begin.dispatch;
            Require(begin.dispatch == dispatch && begin.value == index && begin.event == 16);
            const Event body = Take(Kind::Body);
            Require(body.value == index && body.argument == reinterpret_cast<std::uint64_t>(&context));
            const Event end = Take(Kind::Job);
            Require(end.dispatch == dispatch && end.value == index && end.event == 32);
        }
        const Event result = Take(Kind::Dispatch);
        Require(result.name == name && result.sequence == sequence && result.dispatch == dispatch && result.value == count);
        Require(result.entry == reinterpret_cast<std::uint64_t>(&Job) && result.argument == reinterpret_cast<std::uint64_t>(&context));
        return dispatch;
    }

    void Done() const { Require(next == records.size()); }
};

void EmptyAndIdentityCase() {
    Fixture fixture;
    const char* cpuName = "cpu";
    const char* gpuName = "compute";
    ISequence* cpu0 = fixture.Create(cpuName);
    ISequence* cpu1 = fixture.Create(nullptr);
    ISequence* gpu0 = fixture.Create(gpuName, true);
    ISequence* gpu1 = fixture.Create(nullptr, true);
    ISequence* unused = nullptr;
    Require(fixture.factory->Create(&unused, 1, 1, 0, 1, "overflow") == static_cast<int>(0x81580006u));
    Require(fixture.factory->Create(nullptr, 1, 1, 0, 1, "null") == static_cast<int>(0x81580001u));
    for (ISequence* sequence : {cpu0, cpu1, gpu0, gpu1}) {
        Require(sequence->SyncPoint() == 0);
        Require(sequence->Wait() == 0);
    }
    Require(fixture.factory->Destroy(cpu0) == 0);
    Require(fixture.factory->Destroy(cpu1) == 0);
    Require(fixture.factory->DestroyCompute(gpu0) == 0);
    Require(fixture.factory->DestroyCompute(gpu1) == 0);
    ISequence* reused = fixture.Create(nullptr);
    Require(fixture.factory->Destroy(reused) == 0);
    fixture.Stop();
    Reader reader(fixture.id);
    reader.Sequence(cpuName, 0, 1);
    reader.Sequence(nullptr, 1, 1);
    reader.Sequence(gpuName, 0, 1);
    reader.Sequence(nullptr, 1, 1);
    reader.Sequence(cpuName, 0, 2);
    reader.Sequence(nullptr, 1, 2);
    reader.Sequence(gpuName, 0, 2);
    reader.Sequence(nullptr, 1, 2);
    reader.Sequence(nullptr, 0, 1);
    reader.Sequence(nullptr, 0, 2);
    reader.Done();
}

void BatchCase(bool sync, bool wait, bool compute = false) {
    Fixture fixture;
    const char* name = "sequence";
    const char* firstName = "first";
    const char* secondName = "second";
    ISequence* sequence = fixture.Create(name, compute);
    const std::uint16_t id = compute ? 2 : 0;
    Context first;
    Context second;
    first.released.store(false);
    Require(sequence->Dispatch(Job, &first, 1, firstName) == 0);
    Await(first.entered);
    if (sync) Require(sequence->SyncPoint() == 0);
    if (wait) {
        first.released.store(true);
        Require(sequence->Wait() == 0);
    }
    Require(sequence->Dispatch(Job, &second, 4, secondName) == 0);
    first.released.store(true);
    Require(sequence->Wait() == 0);
    if (compute) Require(fixture.factory->DestroyCompute(sequence) == 0);
    else Require(fixture.factory->Destroy(sequence) == 0);
    fixture.Stop();
    Reader reader(fixture.id);
    reader.Sequence(name, 0, 1);
    reader.Sequence(name, id, 3);
    const auto firstId = reader.Dispatch(firstName, first, 1, id);
    if (sync || wait) {
        reader.Sequence(name, id, 4);
        reader.Sequence(name, id, 3);
    }
    const auto secondId = reader.Dispatch(secondName, second, 4, id);
    if (!wait) Require(firstId != secondId);
    reader.Sequence(name, id, 4);
    reader.Sequence(name, 0, 2);
    reader.Done();
}

void ConcurrentCase() {
    Fixture fixture(4);
    ISequence* sequence = fixture.Create(nullptr);
    Context context;
    context.released.store(false);
    Require(sequence->Dispatch(Job, &context, 8, nullptr) == 0);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (context.calls.load() < 4 && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    Require(context.calls.load() == 4);
    context.released.store(true);
    Require(sequence->Wait() == 0);
    Require(fixture.factory->Destroy(sequence) == 0);
    fixture.Stop();
    Reader reader(fixture.id);
    reader.Sequence(nullptr, 0, 1);
    reader.Sequence(nullptr, 0, 3);
    std::array<std::uint16_t, 8> states{};
    std::uint16_t dispatch = 0;
    for (std::size_t index = 0; index < states.size() * 3; ++index) {
        Require(reader.next < reader.records.size());
        const Event event = reader.records[reader.next++];
        Require(event.value < states.size());
        auto& state = states[event.value];
        if (event.kind == Kind::Job) {
            if (index == 0) dispatch = event.dispatch;
            Require(event.manager == fixture.id && event.dispatch == dispatch);
            Require((state == 0 && event.event == 16) || (state == 2 && event.event == 32));
        } else {
            Require(event.kind == Kind::Body && state == 1 && event.argument == reinterpret_cast<std::uint64_t>(&context));
        }
        ++state;
    }
    for (const auto state : states) Require(state == 3);
    const Event metadata = reader.Take(Kind::Dispatch);
    Require(metadata.dispatch == dispatch && metadata.value == 8 && metadata.sequence == 0 && metadata.name == nullptr);
    Require(metadata.entry == reinterpret_cast<std::uint64_t>(&Job) && metadata.argument == reinterpret_cast<std::uint64_t>(&context));
    reader.Sequence(nullptr, 0, 4);
    reader.Sequence(nullptr, 0, 2);
    reader.Done();
}

void GpuBarrierCase(const char* name, bool mixed, bool cpuAfter) {
    currentCase.store(name);
    Step("start the job manager");
    Fixture fixture;
    currentManager.store(Implementation(fixture.object.data()));
    ISequence* sequence = fixture.Create(nullptr, true);
    alignas(256) static const std::array<std::uint32_t, 1> code{0xbf810000u};
    const auto address = reinterpret_cast<std::uint64_t>(code.data());
    const std::array<ShaderRegister, 7> registers{{{0x20c, static_cast<std::uint32_t>(address >> 8)}, {0x20d, static_cast<std::uint32_t>(address >> 40) & 0xff}, {0x207, 1}, {0x208, 1}, {0x209, 1}, {0x212, 0}, {0x213, 0}}};
    const std::array<std::uint32_t, 8> specials{0, 0, 0, 0, 1, 0, 0, 0};
    const ShaderRegister* registerPointer = registers.data();
    const std::uint32_t* specialPointer = specials.data();
    std::array<std::uint8_t, 0x80> shader{};
    std::memcpy(shader.data() + 0x20, &registerPointer, sizeof(registerPointer));
    std::memcpy(shader.data() + 0x28, &specialPointer, sizeof(specialPointer));
    shader[0x5c] = static_cast<std::uint8_t>(registers.size());
    alignas(64) std::uint32_t gate = 0;
    currentGate.store(&gate);
    alignas(256) std::array<std::uint32_t, 32> commands{};
    CommandBuffer buffer{commands.data(), commands.data() + commands.size(), commands.data(), commands.data() + commands.size(), nullptr, nullptr, 0};
    Require(sceAgcAcbWaitRegMem(&buffer, 0, 3, 3, &gate, 1, 0xffffffffu, 0x190) != nullptr);
    const Packet packet{commands.data(), static_cast<std::uint32_t>(buffer.cursor_up - commands.data()), 0, {}};
    Step("submit the gate");
    Require(sceAgcDriverSubmitAcb(0x21, &packet) == 0);
    Context context;
    if (mixed) {
        context.released.store(false);
        Require(sequence->Dispatch(Job, &context, 1, nullptr) == 0);
        Await(context.entered);
    }
    Step("dispatch compute");
    Require(sequence->DispatchCompute(shader.data(), nullptr, 1, 1, 1, nullptr) == 0);
    Require(sequence->SyncPoint() == 0);
    if (cpuAfter) {
        Require(sequence->Dispatch(Job, &context, 1, nullptr) == 0);
        Require(sequence->SyncPoint() == 0);
    }
    Require(sequence->DispatchCompute(shader.data(), nullptr, 1, 1, 1, nullptr) == 0);
    context.released.store(true);
    std::atomic_ref<std::uint32_t>(gate).store(1);
    Step("wait for the sequence");
    Require(sequence->Wait() == 0);
    Step("destroy the sequence");
    Require(fixture.factory->DestroyCompute(sequence) == 0);
    currentGate.store(nullptr);
    currentManager.store(nullptr);
    Step("stop the job manager");
    fixture.Stop();
    Step("check the events");
    Reader reader(fixture.id);
    reader.Sequence(nullptr, 0, 1);
    reader.Sequence(nullptr, 2, 3);
    if (cpuAfter) {
        reader.Sequence(nullptr, 2, 4);
        reader.Sequence(nullptr, 2, 3);
    }
    if (mixed || cpuAfter) {
        reader.Dispatch(nullptr, context, 1, 2);
        reader.Sequence(nullptr, 2, 4);
        reader.Sequence(nullptr, 2, 3);
    }
    reader.Sequence(nullptr, 2, 4);
    reader.Sequence(nullptr, 0, 2);
    reader.Done();
}

int ReportCase() {
    HangReport report(std::chrono::milliseconds(500));
    currentCase.store("a job that never ends");
    Fixture fixture;
    currentManager.store(Implementation(fixture.object.data()));
    ISequence* sequence = fixture.Create(nullptr);
    Context context;
    context.released.store(false);
    Require(sequence->Dispatch(Job, &context, 1, nullptr) == 0);
    Step("wait for the sequence");
    Require(sequence->Wait() == 0);
    return 0;
}

void ShutdownCase(bool queued) {
    Fixture fixture;
    ISequence* sequence = fixture.Create(nullptr);
    Context first;
    Context canceled;
    first.released.store(false);
    Require(sequence->Dispatch(Job, &first, 1, nullptr) == 0);
    Await(first.entered);
    if (queued) {
        Require(sequence->SyncPoint() == 0);
        Require(sequence->Dispatch(Job, &canceled, 1, "canceled") == 0);
    }
    std::atomic<bool> stopping{false};
    std::thread stopper([&] {
        stopping.store(true);
        fixture.Stop();
    });
    Await(stopping);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    first.released.store(true);
    stopper.join();
    Require(!canceled.entered.load());
    Reader reader(fixture.id);
    reader.Sequence(nullptr, 0, 1);
    reader.Sequence(nullptr, 0, 3);
    reader.Dispatch(nullptr, first, 1);
    if (queued) {
        reader.Sequence(nullptr, 0, 4);
        reader.Sequence(nullptr, 0, 3);
    }
    reader.Done();
}

}

extern "C" {

int APS5_VABI sceRazorCpuJobManagerSequence(const char* name, std::uint16_t manager, std::uint16_t sequence, std::uint16_t event) {
    Record({Kind::Sequence, name, manager, sequence, 0, 0, event, 0, 0});
    return -1;
}

int APS5_VABI sceRazorCpuJobManagerJob(std::uint16_t manager, std::uint16_t dispatch, std::uint16_t index, std::uint16_t event) {
    Record({Kind::Job, nullptr, manager, 0, dispatch, index, event, 0, 0});
    return -1;
}

int APS5_VABI sceRazorCpuJobManagerDispatch(const char* name, std::uint16_t manager, std::uint16_t sequence, std::uint16_t dispatch, std::uint16_t count, std::uint64_t entry, std::uint64_t argument) {
    Record({Kind::Dispatch, name, manager, sequence, dispatch, count, 0, entry, argument});
    return -1;
}

}

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "gpu") == 0) {
        HangReport report(std::chrono::seconds(15));
        Step("open the device");
        auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        device.reset();
        GpuBarrierCase("compute only", false, false);
        GpuBarrierCase("CPU job after compute", false, true);
        GpuBarrierCase("CPU job before compute", true, false);
        currentCase.store("none");
        Step("shut the driver down");
        AgcDriverShutdown_nid_postfix();
        std::puts("job manager GPU profiler tests passed");
        return 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "report") == 0) return ReportCase();
    if (argc != 1) return 2;
    EmptyAndIdentityCase();
    BatchCase(false, false);
    BatchCase(true, false);
    BatchCase(false, true);
    BatchCase(true, false, true);
    ConcurrentCase();
    ShutdownCase(false);
    ShutdownCase(true);
    std::puts("job manager profiler tests passed");
}
