#include "prx/libSceAgcDriver/Execution/include/MetalPipelineArchive.hpp"

#include "ShaderCacheDirectory.hpp"

#include <sys/sysctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <system_error>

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

std::mutex& GpuArchiverWatch() {
    static std::mutex watch;
    return watch;
}

std::vector<std::string> NewGpuArchiverFolders(const std::filesystem::path& directory, const std::set<std::string>& before) {
    const auto after = GpuArchiverFolders(directory);
    std::vector<std::string> created;
    std::set_difference(after.begin(), after.end(), before.begin(), before.end(), std::back_inserter(created));
    return created;
}

namespace {

constexpr auto SaveInterval = std::chrono::seconds(30);
constexpr std::size_t MaxSegments = 8;

template <typename TStep>
auto WatchingArchiver(PipelineArchive& owner, TStep&& step) {
    if (owner.archiverSettled.load(std::memory_order_acquire)) return step();
    std::lock_guard watch(GpuArchiverWatch());
    if (owner.archiverSettled.load(std::memory_order_relaxed)) return step();
    const auto directory = GpuArchiverDirectory();
    const auto before = GpuArchiverFolders(directory);
    const auto result = step();
    const auto created = NewGpuArchiverFolders(directory, before);
    if (created.size() == 1u) owner.archiver = directory / created.front();
    if (!created.empty()) owner.archiverSettled.store(true, std::memory_order_release);
    return result;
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
    return std::chrono::steady_clock::now() - owner.saved >= SaveInterval;
}

template <typename TState, typename TBuild, typename TAdd>
TState Archived(PipelineArchive& owner, TBuild&& build, TAdd&& add) {
    bool due = false;
    TState state = nil;
    {
        std::shared_lock shared(owner.use);
        state = build(MTLPipelineOptionFailOnBinaryArchiveMiss);
        if (state != nil) {
            if (owner.compacting && WatchingArchiver(owner, add)) due = NoteAdded(owner);
        } else if (WatchingArchiver(owner, add)) {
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
    if (archiver.empty()) return;
    std::error_code failed;
    std::filesystem::remove_all(archiver, failed);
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
    owner.compacting = owner.loaded.size() > MaxSegments;
    static std::atomic<unsigned> opened{0};
    owner.ownPath = directory / (std::to_string(static_cast<long long>(std::time(nullptr))) + "-" + std::to_string(getpid()) + "-" + std::to_string(opened.fetch_add(1)) + ".metallib");
}

bool SavePipelineArchive(PipelineArchive& owner) {
    std::unique_lock exclusive(owner.use);
    std::lock_guard lock(owner.mutex);
    owner.saved = std::chrono::steady_clock::now();
    if (owner.own == nil || owner.unsaved == 0) return true;
    std::error_code failed;
    std::filesystem::create_directories(owner.ownPath.parent_path(), failed);
    auto temporary = owner.ownPath;
    temporary += ".tmp";
    NSError* error = nil;
    if (!WatchingArchiver(owner, [&] { return static_cast<bool>([owner.own serializeToURL:UrlOf(temporary) error:&error]); })) {
        Report("cannot write", temporary, error);
        std::filesystem::remove(temporary, failed);
        return false;
    }
    std::filesystem::rename(temporary, owner.ownPath, failed);
    if (failed) {
        std::filesystem::remove(temporary, failed);
        return false;
    }
    owner.unsaved = 0;
    if (owner.compacting && !owner.pruned) {
        for (const auto& segment : owner.loaded) std::filesystem::remove(segment, failed);
        owner.pruned = true;
    }
    return true;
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
