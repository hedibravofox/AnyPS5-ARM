#include "prx/libSceAgcDriver/Execution/include/MetalPipelineArchive.hpp"

#include "ShaderCacheDirectory.hpp"
#include "prx/libkernel/Time/include/Time.hpp"

#include <pthread.h>

#include <sys/sysctl.h>
#include <unistd.h>
#include <string_view>
#include <fstream>
#include <cerrno>
#include <signal.h>
#include <sys/file.h>
#include <fcntl.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <system_error>
#include <shared_mutex>

namespace AgcDriver::Metal {

std::string OperatingSystemBuild() {
    char build[64] = {};
    std::size_t size = sizeof(build);
    if (sysctlbyname("kern.osversion", build, &size, nullptr, 0) != 0 || build[0] == '\0') return {};
    return build;
}

std::string FileNameOf(NSString* name) {
    std::string result;
    for (const char* c = name.UTF8String; c != nullptr && *c != '\0'; ++c) {
        const bool kept = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9');
        result += kept ? *c : '-';
    }
    return result;
}

std::filesystem::path GpuArchiverDirectory() {
    char cache[1024] = {};
    if (confstr(_CS_DARWIN_USER_CACHE_DIR, cache, sizeof(cache)) == 0 || cache[0] == '\0') return {};
    NSString* bundle = NSBundle.mainBundle.bundleIdentifier;
    if (bundle.length != 0) return std::filesystem::path(cache) / bundle.UTF8String / "com.apple.gpuarchiver";
    return std::filesystem::path(cache) / "com.apple.gpuarchiver";
}

namespace {

std::set<std::string> GpuArchiverFolders(const std::filesystem::path& directory) {
    std::set<std::string> folders;
    if (directory.empty()) return folders;
    std::error_code failed;
    for (std::filesystem::directory_iterator it(directory, failed), end; !failed && it != end; it.increment(failed)) {
        const auto name = it->path().filename().string();
        if (name.starts_with("gpuarchiver-")) folders.insert(name);
    }
    return folders;
}

struct ArchiverGate {
    TurnMutex turnstile;
    std::shared_mutex steps;
    std::mutex state;
    bool started = false;
    std::set<std::string> seen;
    std::vector<std::filesystem::path> fromAdds;
    std::size_t archives = 0;
};

ArchiverGate& Gate() {
    static auto& gate = *new ArchiverGate;
    return gate;
}

constexpr std::string_view JournalPrefix = ".aps5-owned-";

std::string ProcessStart(pid_t pid) {
    int name[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(pid)};
    kinfo_proc info{};
    std::size_t size = sizeof(info);
    if (sysctl(name, 4, &info, &size, nullptr, 0) != 0 || size == 0 || info.kp_proc.p_pid != pid) return {};
    return std::to_string(info.kp_proc.p_starttime.tv_sec) + "-" + std::to_string(info.kp_proc.p_starttime.tv_usec);
}

std::string JournalName(pid_t pid, const std::string& start) {
    return std::string(JournalPrefix) + std::to_string(pid) + "-" + start;
}

std::filesystem::path OwnJournal(const std::filesystem::path& directory) {
    static const auto& start = *new std::string(ProcessStart(getpid()));
    return directory / JournalName(getpid(), start);
}

std::vector<std::string> JournalEntries(const std::filesystem::path& journal) {
    std::vector<std::string> entries;
    std::ifstream in(journal);
    for (std::string line; std::getline(in, line);)
        if (line.starts_with("gpuarchiver-") && line.find('/') == std::string::npos) entries.push_back(line);
    return entries;
}

void WriteJournal(const std::filesystem::path& journal, const std::vector<std::string>& entries) {
    std::ofstream out(journal, std::ios::trunc);
    for (const auto& entry : entries) out << entry << '\n';
}

bool JournalAbandoned(const std::string& name) {
    const auto rest = name.substr(JournalPrefix.size());
    const auto dash = rest.find('-');
    if (dash == std::string::npos) return false;
    pid_t pid = 0;
    try {
        pid = static_cast<pid_t>(std::stol(rest.substr(0, dash)));
    } catch (const std::exception&) {
        return false;
    }
    if (pid <= 0) return false;
    if (kill(pid, 0) != 0 && errno == ESRCH) return true;
    const auto start = ProcessStart(pid);
    return !start.empty() && start != rest.substr(dash + 1);
}

void ReclaimAbandoned(const std::filesystem::path& directory) {
    std::error_code failed;
    std::vector<std::filesystem::path> journals;
    for (std::filesystem::directory_iterator it(directory, failed), end; !failed && it != end; it.increment(failed)) {
        const auto name = it->path().filename().string();
        if (name.starts_with(JournalPrefix) && JournalAbandoned(name)) journals.push_back(it->path());
    }
    for (const auto& journal : journals) {
        for (const auto& entry : JournalEntries(journal)) std::filesystem::remove_all(directory / entry, failed);
        std::filesystem::remove(journal, failed);
    }
}

int GpuArchiverLock(const std::filesystem::path& directory) {
    static int descriptor = -1;
    static bool reclaimed = false;
    if (descriptor < 0) {
        std::error_code failed;
        std::filesystem::create_directories(directory, failed);
        descriptor = open((directory / ".aps5-gpuarchiver.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (descriptor < 0) return -1;
    }
    while (flock(descriptor, LOCK_EX) != 0)
        if (errno != EINTR) return -1;
    if (!reclaimed) {
        reclaimed = true;
        ReclaimAbandoned(directory);
    }
    return descriptor;
}

void GpuArchiverUnlock(int descriptor) {
    if (descriptor >= 0) flock(descriptor, LOCK_UN);
}

bool OwnGameFolder() {
    NSString* bundle = NSBundle.mainBundle.bundleIdentifier;
    return bundle.length != 0 && [bundle hasPrefix:@"org.anyps5."];
}

bool Alone(const std::filesystem::path& directory) {
    const auto own = OwnJournal(directory).filename().string();
    std::error_code failed;
    for (std::filesystem::directory_iterator it(directory, failed), end; !failed && it != end; it.increment(failed)) {
        const auto name = it->path().filename().string();
        if (name.starts_with(JournalPrefix) && name != own && !JournalAbandoned(name)) return false;
    }
    return true;
}

void SweepBetweenSteps(const std::filesystem::path& directory, const std::set<std::string>& now) {
    auto& gate = Gate();
    std::lock_guard lock(gate.state);
    const auto journal = OwnJournal(directory);
    if (!gate.started) {
        gate.started = true;
        gate.seen = now;
        if (!std::filesystem::exists(journal)) WriteJournal(journal, {});
        return;
    }
    std::vector<std::string> newcomers;
    std::set_difference(now.begin(), now.end(), gate.seen.begin(), gate.seen.end(), std::back_inserter(newcomers));
    gate.seen = now;
    if (newcomers.empty() || gate.archives == 0 || !OwnGameFolder() || !Alone(directory)) return;
    auto entries = JournalEntries(journal);
    entries.insert(entries.end(), newcomers.begin(), newcomers.end());
    WriteJournal(journal, entries);
    for (const auto& name : newcomers) gate.fromAdds.push_back(directory / name);
}

void ForgetEmptyJournal() {
    const auto directory = GpuArchiverDirectory();
    if (directory.empty()) return;
    const std::lock_guard turn(Gate().turnstile);
    const std::lock_guard exclusive(Gate().steps);
    const auto descriptor = GpuArchiverLock(directory);
    const auto journal = OwnJournal(directory);
    std::error_code failed;
    if (JournalEntries(journal).empty()) std::filesystem::remove(journal, failed);
    {
        std::lock_guard lock(Gate().state);
        Gate().started = false;
    }
    GpuArchiverUnlock(descriptor);
}

void NoteSeen(const std::filesystem::path& directory) {
    const auto now = GpuArchiverFolders(directory);
    std::lock_guard lock(Gate().state);
    Gate().seen = now;
}

}

std::vector<std::filesystem::path> RecordedArchiverFolders(PipelineArchive& owner) {
    std::vector<std::filesystem::path> folders;
    {
        std::lock_guard lock(owner.recorded);
        folders = owner.archivers;
    }
    std::lock_guard lock(Gate().state);
    folders.insert(folders.end(), Gate().fromAdds.begin(), Gate().fromAdds.end());
    return folders;
}

void TurnMutex::lock() {
    std::unique_lock held(mutex);
    const auto ticket = next++;
    changed.wait(held, [&] { return serving == ticket; });
}

void TurnMutex::unlock() {
    {
        std::lock_guard held(mutex);
        ++serving;
    }
    changed.notify_all();
}

GpuArchiverShare::GpuArchiverShare() {
    std::lock_guard pass(Gate().turnstile);
    shared = std::shared_lock(Gate().steps);
}

GpuArchiverClaim::GpuArchiverClaim() : turn(Gate().turnstile), exclusive(Gate().steps), directory(GpuArchiverDirectory()) {
    if (directory.empty()) return;
    descriptor = GpuArchiverLock(directory);
    if (descriptor < 0) {
        directory.clear();
        return;
    }
    before = GpuArchiverFolders(directory);
    SweepBetweenSteps(directory, before);
}

GpuArchiverClaim::~GpuArchiverClaim() {
    if (!directory.empty()) NoteSeen(directory);
    GpuArchiverUnlock(descriptor);
}

std::vector<std::filesystem::path> GpuArchiverClaim::Take() {
    std::vector<std::filesystem::path> created;
    if (directory.empty()) return created;
    const auto after = GpuArchiverFolders(directory);
    std::vector<std::string> names;
    std::set_difference(after.begin(), after.end(), before.begin(), before.end(), std::back_inserter(names));
    before = after;
    if (names.size() != 1u) {
        if (names.size() > 1u) {
            static std::atomic<int> reported{0};
            if (reported.fetch_add(1) < 4) std::fprintf(stderr, "[metal-archive] %zu archiver folders appeared during one archive step; another program made some of them, so none is removed\n", names.size());
        }
        return created;
    }
    const auto journal = OwnJournal(directory);
    auto entries = JournalEntries(journal);
    entries.insert(entries.end(), names.begin(), names.end());
    WriteJournal(journal, entries);
    for (const auto& name : names) created.push_back(directory / name);
    return created;
}

void ReleaseGpuArchiverFolders(const std::vector<std::filesystem::path>& folders) {
    if (folders.empty()) return;
    const std::lock_guard turn(Gate().turnstile);
    const std::lock_guard exclusive(Gate().steps);
    const auto directory = folders.front().parent_path();
    const auto descriptor = GpuArchiverLock(directory);
    std::error_code failed;
    const auto journal = OwnJournal(directory);
    auto entries = JournalEntries(journal);
    for (const auto& folder : folders) {
        std::filesystem::remove_all(folder, failed);
        std::erase(entries, folder.filename().string());
    }
    WriteJournal(journal, entries);
    {
        std::lock_guard lock(Gate().state);
        for (const auto& folder : folders) Gate().seen.erase(folder.filename().string());
    }
    GpuArchiverUnlock(descriptor);
}

namespace {

constexpr auto FirstSaveInterval = std::chrono::seconds(30);
constexpr auto LongestSaveInterval = std::chrono::seconds(480);

template <typename TStep>
auto WatchingArchiver(PipelineArchive& owner, TStep&& step) {
    GpuArchiverClaim claim;
    const auto result = step();
    const auto created = claim.Take();
    if (!created.empty()) {
        std::lock_guard lock(owner.recorded);
        owner.archivers.insert(owner.archivers.end(), created.begin(), created.end());
    }
    return result;
}

template <typename TAdd>
bool SharedAdd(TAdd&& add) {
    GpuArchiverShare share;
    return add();
}

std::filesystem::path OwnSegmentPath(const std::filesystem::path& directory) {
    static std::atomic<unsigned> opened{0};
    return directory / (std::to_string(static_cast<long long>(std::time(nullptr))) + "-" + std::to_string(getpid()) + "-" + std::to_string(opened.fetch_add(1)) + ".metallib");
}

NSURL* UrlOf(const std::filesystem::path& path) {
    return [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
}

void Report(const char* what, const std::filesystem::path& path, NSError* error) {
    static std::atomic<int> reported{0};
    if (reported.fetch_add(1) < 4) std::fprintf(stderr, "[metal-archive] %s %s: %s\n", what, path.string().c_str(), error != nil ? error.localizedDescription.UTF8String : "unknown error");
}

bool NoteAdded(PipelineArchive& owner) {
    std::lock_guard lock(owner.mutex);
    ++owner.unsaved;
    return std::chrono::steady_clock::now() - owner.saved >= owner.interval;
}

template <typename TState, typename TBuild, typename TAdd>
TState Archived(PipelineArchive& owner, TBuild&& build, TAdd&& add) {
    bool due = false;
    TState state = nil;
    {
        std::shared_lock shared(owner.use);
        state = build(MTLPipelineOptionFailOnBinaryArchiveMiss);
        if (state == nil && SharedAdd(add)) {
            due = NoteAdded(owner);
            state = build(MTLPipelineOptionFailOnBinaryArchiveMiss);
        }
    }
    if (due) static_cast<void>(SavePipelineArchive(owner));
    return state;
}

}

PipelineArchive::~PipelineArchive() {
    own = nil;
    lookup = nil;
    ReleaseGpuArchiverFolders(archivers);
    if (!counted) return;
    std::vector<std::filesystem::path> fromAdds;
    {
        GpuArchiverClaim last;
        std::lock_guard lock(Gate().state);
        if (--Gate().archives != 0) return;
        fromAdds.swap(Gate().fromAdds);
    }
    ReleaseGpuArchiverFolders(fromAdds);
    ForgetEmptyJournal();
}

std::filesystem::path PipelineArchiveDirectory(id<MTLDevice> device) {
    if (std::getenv("APS5_NO_METAL_ARCHIVE") != nullptr) return {};
    const auto root = ShaderRecompiler::ShaderCacheDirectory();
    const auto build = OperatingSystemBuild();
    if (root.empty() || build.empty()) return {};
    return root / "metal-archive" / build / FileNameOf(device.name);
}

void OpenPipelineArchive(PipelineArchive& owner, id<MTLDevice> device, const std::filesystem::path& directory) {
    if (directory.empty()) return;
    std::vector<std::filesystem::path> segments;
    std::error_code failed;
    for (std::filesystem::directory_iterator it(directory, failed), end; !failed && it != end; it.increment(failed)) {
        if (it->path().extension() == ".metallib") segments.push_back(it->path());
    }
    std::sort(segments.begin(), segments.end());
    if (segments.size() > PipelineArchiveSegments) {
        const auto dropped = segments.size() - PipelineArchiveSegments;
        for (std::size_t segment = 0; segment < dropped; ++segment) std::filesystem::remove(segments[segment], failed);
        segments.erase(segments.begin(), segments.begin() + static_cast<std::ptrdiff_t>(dropped));
    }
    NSMutableArray<id<MTLBinaryArchive>>* lookup = [NSMutableArray array];
    for (const auto& segment : segments) {
        MTLBinaryArchiveDescriptor* descriptor = [MTLBinaryArchiveDescriptor new];
        descriptor.url = UrlOf(segment);
        NSError* error = nil;
        if (id<MTLBinaryArchive> archive = [device newBinaryArchiveWithDescriptor:descriptor error:&error]) {
            [lookup addObject:archive];
            owner.loaded.push_back(segment);
        } else {
            Report("cannot read", segment, error);
        }
    }
    NSError* error = nil;
    owner.own = [device newBinaryArchiveWithDescriptor:[MTLBinaryArchiveDescriptor new] error:&error];
    if (owner.own == nil) {
        Report("cannot make an archive for", directory, error);
        return;
    }
    [lookup addObject:owner.own];
    owner.lookup = lookup;
    {
        GpuArchiverClaim start;
        std::lock_guard lock(Gate().state);
        ++Gate().archives;
        owner.counted = true;
    }
    owner.interval = FirstSaveInterval;
    owner.ownPath = OwnSegmentPath(directory);
}

namespace {

void NoteSave(PipelineArchive& owner, PipelineArchiveSave& record, std::chrono::steady_clock::time_point begun) {
    record.durationUs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begun).count());
    ++owner.saves;
    std::fprintf(stderr, "[metal-archive] save start_us=%llu ms=%.1f pipelines=%llu bytes=%llu thread=%llu result=%s\n", static_cast<unsigned long long>(record.startUs), static_cast<double>(record.durationUs) / 1000.0, static_cast<unsigned long long>(record.pipelines), static_cast<unsigned long long>(record.bytes), static_cast<unsigned long long>(record.thread), record.written ? "ok" : record.error.c_str());
    owner.lastSave = record;
}

void StartNewArchive(PipelineArchive& owner, bool keepOld) {
    NSMutableArray<id<MTLBinaryArchive>>* lookup = [NSMutableArray array];
    for (id<MTLBinaryArchive> archive in owner.lookup)
        if (keepOld || archive != owner.own) [lookup addObject:archive];
    id<MTLDevice> device = owner.own.device;
    owner.own = nil;
    owner.unsaved = 0;
    owner.ownPath = OwnSegmentPath(owner.ownPath.parent_path());
    NSError* error = nil;
    owner.own = [device newBinaryArchiveWithDescriptor:[MTLBinaryArchiveDescriptor new] error:&error];
    if (owner.own == nil) {
        Report("cannot make a new archive for", owner.ownPath.parent_path(), error);
        owner.lookup = nil;
        return;
    }
    [lookup addObject:owner.own];
    owner.lookup = lookup;
}

}

bool SavePipelineArchive(PipelineArchive& owner) {
    std::unique_lock exclusive(owner.use);
    std::lock_guard lock(owner.mutex);
    owner.saved = std::chrono::steady_clock::now();
    if (owner.own == nil || owner.unsaved == 0) return true;
    PipelineArchiveSave record;
    record.startUs = sceKernelGetProcessTime();
    record.pipelines = owner.unsaved;
    pthread_threadid_np(nullptr, &record.thread);
    const auto begun = std::chrono::steady_clock::now();
    std::error_code failed;
    std::filesystem::create_directories(owner.ownPath.parent_path(), failed);
    auto temporary = owner.ownPath;
    temporary += ".tmp";
    NSError* error = nil;
    if (!WatchingArchiver(owner, [&] { return static_cast<bool>([owner.own serializeToURL:UrlOf(temporary) error:&error]); })) {
        Report("cannot write", temporary, error);
        std::filesystem::remove(temporary, failed);
        record.error = error != nil ? error.localizedDescription.UTF8String : "unknown error";
        NoteSave(owner, record, begun);
        StartNewArchive(owner, false);
        return false;
    }
    std::filesystem::rename(temporary, owner.ownPath, failed);
    const bool renamed = !failed;
    if (renamed) {
        record.written = true;
        record.bytes = std::filesystem::file_size(owner.ownPath, failed);
    } else {
        record.error = "cannot rename: " + failed.message();
        std::filesystem::remove(temporary, failed);
    }
    NoteSave(owner, record, begun);
    owner.interval = std::min<std::chrono::steady_clock::duration>(owner.interval * 2, LongestSaveInterval);
    StartNewArchive(owner, true);
    return renamed;
}

id<MTLRenderPipelineState> ArchivedRenderPipeline(PipelineArchive& owner, id<MTLDevice> device, MTLRenderPipelineDescriptor* descriptor, MTLPipelineOption options, MTLAutoreleasedRenderPipelineReflection* reflection, NSError** error) {
    if (owner.own != nil) {
        descriptor.binaryArchives = owner.lookup;
        id<MTLRenderPipelineState> found = Archived<id<MTLRenderPipelineState>>(owner, [&](MTLPipelineOption failure) {
            NSError* missed = nil;
            return [device newRenderPipelineStateWithDescriptor:descriptor options:options | failure reflection:reflection error:&missed];
        }, [&] {
            NSError* refused = nil;
            return static_cast<bool>([owner.own addRenderPipelineFunctionsWithDescriptor:descriptor error:&refused]);
        });
        descriptor.binaryArchives = nil;
        if (found != nil) return found;
    }
    return [device newRenderPipelineStateWithDescriptor:descriptor options:options reflection:reflection error:error];
}

id<MTLComputePipelineState> ArchivedComputePipeline(PipelineArchive& owner, id<MTLDevice> device, MTLComputePipelineDescriptor* descriptor, MTLPipelineOption options, MTLAutoreleasedComputePipelineReflection* reflection, NSError** error) {
    if (owner.own != nil) {
        descriptor.binaryArchives = owner.lookup;
        id<MTLComputePipelineState> found = Archived<id<MTLComputePipelineState>>(owner, [&](MTLPipelineOption failure) {
            NSError* missed = nil;
            return [device newComputePipelineStateWithDescriptor:descriptor options:options | failure reflection:reflection error:&missed];
        }, [&] {
            NSError* refused = nil;
            return static_cast<bool>([owner.own addComputePipelineFunctionsWithDescriptor:descriptor error:&refused]);
        });
        descriptor.binaryArchives = nil;
        if (found != nil) return found;
    }
    return [device newComputePipelineStateWithDescriptor:descriptor options:options reflection:reflection error:error];
}

}
