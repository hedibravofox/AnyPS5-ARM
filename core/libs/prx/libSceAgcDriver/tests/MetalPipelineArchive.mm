#include "prx/libSceAgcDriver/Execution/include/MetalPipelineArchive.hpp"

#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <fstream>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <future>
#include <atomic>
#include <chrono>
#include <set>
#include <vector>

extern char** environ;

namespace {

using namespace AgcDriver::Metal;

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal pipeline archive: " + what);
}

std::vector<std::filesystem::path> Segments(const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> segments;
    std::error_code failed;
    for (std::filesystem::directory_iterator it(directory, failed), end; !failed && it != end; it.increment(failed)) {
        if (it->path().extension() == ".metallib") segments.push_back(it->path());
    }
    return segments;
}

id<MTLLibrary> Library(id<MTLDevice> device, std::uint32_t factor) {
    const std::string source = "#include <metal_stdlib>\nusing namespace metal;\n"
                               "kernel void scale(device uint* out [[buffer(0)]], uint i [[thread_position_in_grid]]) { out[i] = i * " + std::to_string(factor) + "u; }\n"
                               "vertex float4 corner(uint i [[vertex_id]]) { return float4(float(i & 1u) * 2.0 - 1.0, float(i >> 1u) * 2.0 - 1.0, 0.0, 1.0); }\n"
                               "fragment float4 shade() { return float4(" + std::to_string(factor) + ".0 / 255.0, 0.0, 0.0, 1.0); }\n";
    NSError* error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:source.c_str()] options:nil error:&error];
    Expect(library != nil, "the test library does not compile");
    return library;
}

std::uint32_t Scaled(id<MTLDevice> device, id<MTLComputePipelineState> state) {
    id<MTLBuffer> out = [device newBufferWithLength:4 * sizeof(std::uint32_t) options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
    [encoder setComputePipelineState:state];
    [encoder setBuffer:out offset:0 atIndex:0];
    [encoder dispatchThreads:MTLSizeMake(4, 1, 1) threadsPerThreadgroup:MTLSizeMake(4, 1, 1)];
    [encoder endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    return static_cast<const std::uint32_t*>(out.contents)[3];
}

std::uint64_t AddCompute(PipelineArchive& archive, id<MTLDevice> device, std::uint32_t factor) {
    const auto before = archive.unsaved;
    MTLComputePipelineDescriptor* descriptor = [MTLComputePipelineDescriptor new];
    descriptor.computeFunction = [Library(device, factor) newFunctionWithName:@"scale"];
    NSError* error = nil;
    id<MTLComputePipelineState> state = ArchivedComputePipeline(archive, device, descriptor, MTLPipelineOptionNone, nil, &error);
    Expect(state != nil, "a compute pipeline does not build");
    Expect(Scaled(device, state) == 3 * factor, "a compute pipeline computes a wrong value");
    Expect(descriptor.binaryArchives == nil, "the descriptor keeps the archives");
    return archive.unsaved - before;
}

std::uint64_t AddRender(PipelineArchive& archive, id<MTLDevice> device, std::uint32_t factor) {
    const auto before = archive.unsaved;
    id<MTLLibrary> library = Library(device, factor);
    MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
    descriptor.vertexFunction = [library newFunctionWithName:@"corner"];
    descriptor.fragmentFunction = [library newFunctionWithName:@"shade"];
    descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    NSError* error = nil;
    Expect(ArchivedRenderPipeline(archive, device, descriptor, MTLPipelineOptionNone, nil, &error) != nil, "a render pipeline does not build");
    return archive.unsaved - before;
}

std::set<std::string> ArchiverFolderNames() {
    std::set<std::string> names;
    std::error_code failed;
    for (std::filesystem::directory_iterator it(GpuArchiverDirectory(), failed), end; !failed && it != end; it.increment(failed)) {
        const auto name = it->path().filename().string();
        if (name.starts_with("gpuarchiver-")) names.insert(name);
    }
    return names;
}

void HarvestBesideSaves(id<MTLDevice> device, const std::filesystem::path& directory) {
    std::filesystem::create_directories(directory);
    const auto before = ArchiverFolderNames();
    std::atomic<bool> stop{false};
    std::atomic<std::uint32_t> harvested{0};
    std::thread harvester([&] {
        for (std::uint32_t serial = 0; !stop.load(); ++serial) {
            @autoreleasepool {
                std::vector<std::filesystem::path> created;
                {
                    GpuArchiverClaim claim;
                    NSError* error = nil;
                    id<MTLBinaryArchive> made = [device newBinaryArchiveWithDescriptor:[MTLBinaryArchiveDescriptor new] error:&error];
                    MTLComputePipelineDescriptor* descriptor = [MTLComputePipelineDescriptor new];
                    descriptor.computeFunction = [Library(device, 5000 + serial) newFunctionWithName:@"scale"];
                    const auto temporary = directory / (".harvest-" + std::to_string(serial));
                    if (made != nil && [made addComputePipelineFunctionsWithDescriptor:descriptor error:&error] && [made serializeToURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:temporary.c_str()]] error:&error]) harvested.fetch_add(1);
                    std::error_code ignored;
                    std::filesystem::remove(temporary, ignored);
                    created = claim.Take();
                }
                ReleaseGpuArchiverFolders(created);
            }
        }
    });
    std::string failure;
    {
        PipelineArchive archive;
        OpenPipelineArchive(archive, device, directory / "archive");
        for (std::uint32_t round = 0; round < 8 && failure.empty(); ++round) {
            for (std::uint32_t pipeline = 0; pipeline < 4; ++pipeline) {
                const auto factor = 3000 + round * 4 + pipeline;
                if (AddCompute(archive, device, factor) != 1 || AddRender(archive, device, factor) != 1) failure = "round " + std::to_string(round) + " beside harvests does not add its pipelines";
            }
            if (failure.empty() && !SavePipelineArchive(archive)) failure = "round " + std::to_string(round) + " cannot save beside harvests";
            for (const auto& folder : RecordedArchiverFolders(archive))
                if (failure.empty() && !std::filesystem::exists(folder)) failure = "a harvest removed the archiver folder " + folder.string() + " of a live archive";
        }
    }
    stop.store(true);
    harvester.join();
    Expect(failure.empty(), failure);
    Expect(harvested.load() != 0, "no harvest ran beside the saves");
    std::vector<std::string> left;
    for (int wait = 0; wait < 50; ++wait) {
        const auto after = ArchiverFolderNames();
        left.clear();
        std::set_difference(after.begin(), after.end(), before.begin(), before.end(), std::back_inserter(left));
        if (left.empty()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    Expect(left.empty(), std::to_string(left.size()) + " Apple archiver folders made beside harvests are left after every archive is released, " + (left.empty() ? std::string() : left.front()) + " first");
}

void FailedSaveStartsANewArchive(id<MTLDevice> device, const std::filesystem::path& directory) {
    {
        PipelineArchive archive;
        OpenPipelineArchive(archive, device, directory);
        Expect(AddCompute(archive, device, 41) == 1, "a pipeline is not added before a failed save");
        { GpuArchiverClaim settle; }
        const auto recorded = RecordedArchiverFolders(archive);
        Expect(!recorded.empty(), "an archive records no Apple archiver folder before a failed save");
        for (const auto& folder : recorded) std::filesystem::remove_all(folder);
        id<MTLBinaryArchive> failed = archive.own;
        const auto failedPath = archive.ownPath;
        Expect(!SavePipelineArchive(archive), "a save whose Apple archiver folder is gone succeeds");
        Expect(!archive.lastSave.written && !archive.lastSave.error.empty() && archive.lastSave.bytes == 0, "a failed save is not recorded with its error");
        Expect(archive.own != nil && archive.own != failed && ![archive.lookup containsObject:failed] && archive.lookup.count == 1 && [archive.lookup containsObject:archive.own], "a failed save keeps its archive instead of starting a new one");
        Expect(archive.ownPath != failedPath, "the archive after a failed save keeps the failed one's file name");
        Expect(AddCompute(archive, device, 43) == 1, "a pipeline is not added after a failed save");
        Expect(SavePipelineArchive(archive), "a save after a failed one fails");
    }
    PipelineArchive next;
    OpenPipelineArchive(next, device, directory);
    Expect(AddCompute(next, device, 43) == 0, "the next start loses a pipeline added after a failed save");
}

bool ClaimWithin(std::chrono::seconds limit) {
    auto claimed = std::async(std::launch::async, [] {
        GpuArchiverClaim claim;
        return true;
    });
    return claimed.wait_for(limit) == std::future_status::ready && claimed.get();
}

void FailedAddsReleaseTheirSide(id<MTLDevice> device, const std::filesystem::path& directory) {
    try {
        GpuArchiverShare share;
        throw std::runtime_error("an add throws");
    } catch (const std::runtime_error&) {
    }
    Expect(ClaimWithin(std::chrono::seconds(10)), "an add that throws keeps its side of the archiver lock");
    PipelineArchive archive;
    OpenPipelineArchive(archive, device, directory);
    MTLComputePipelineDescriptor* descriptor = [MTLComputePipelineDescriptor new];
    descriptor.computeFunction = [Library(device, 51) newFunctionWithName:@"scale"];
    descriptor.maxTotalThreadsPerThreadgroup = 65535;
    NSError* error = nil;
    const auto before = archive.unsaved;
    ArchivedComputePipeline(archive, device, descriptor, MTLPipelineOptionNone, nil, &error);
    Expect(archive.unsaved == before, "a pipeline Metal refuses is added");
    Expect(ClaimWithin(std::chrono::seconds(10)), "an add that fails keeps its side of the archiver lock");
}

void WaitersGetTheirTurn() {
    constexpr std::uint32_t Turns = 20;
    constexpr std::uint32_t Most = 2000;
    std::atomic<std::uint32_t> claims{0};
    std::atomic<bool> stop{false};
    std::thread claimer([&] {
        while (!stop.load() && claims.load() < Most) {
            GpuArchiverClaim claim;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            claims.fetch_add(1);
        }
    });
    while (claims.load() == 0) std::this_thread::yield();
    std::uint32_t passed = 0;
    for (std::uint32_t turn = 0; turn < Turns; ++turn) {
        const auto before = claims.load();
        if (turn % 2 == 0) {
            GpuArchiverClaim claim;
            passed += claims.load() - before;
        } else {
            GpuArchiverShare share;
            passed += claims.load() - before;
        }
    }
    stop.store(true);
    claimer.join();
    Expect(passed <= Turns * 4, std::to_string(passed) + " claims of another thread went before " + std::to_string(Turns) + " waiting archive steps");
}

std::vector<std::filesystem::path> ArchiverFoldersOf(PipelineArchive& archive, const char* start) {
    const auto recorded = RecordedArchiverFolders(archive);
    Expect(!recorded.empty(), std::string(start) + " records no Apple archiver folder");
    for (const auto& folder : recorded) Expect(std::filesystem::is_directory(folder) && folder.filename().string().starts_with("gpuarchiver-"), std::string(start) + " records " + folder.string() + ", which is no Apple archiver folder");
    return recorded;
}

void ExpectRemoved(const std::vector<std::filesystem::path>& folders) {
    for (const auto& folder : folders) Expect(!std::filesystem::exists(folder), "Apple's archiver folder " + folder.string() + " is left after its archive is released");
}

void PipelinesAreKeptAcrossStarts(id<MTLDevice> device, const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> folders;
    {
        PipelineArchive first;
        OpenPipelineArchive(first, device, directory);
        Expect(AddCompute(first, device, 3) == 1, "a new compute pipeline is not added");
        Expect(AddRender(first, device, 3) == 1, "a new render pipeline is not added");
        Expect(AddCompute(first, device, 3) == 0, "a pipeline added in this start is added again");
        Expect(SavePipelineArchive(first), "the first start cannot save");
        Expect(Segments(directory).size() == 1, "the first start does not write one segment");
        const auto made = ArchiverFoldersOf(first, "the first start");
        folders.insert(folders.end(), made.begin(), made.end());
    }
    ExpectRemoved(folders);
    {
        PipelineArchive second;
        OpenPipelineArchive(second, device, directory);
        Expect(AddCompute(second, device, 3) == 0, "a saved compute pipeline is compiled again");
        Expect(AddRender(second, device, 3) == 0, "a saved render pipeline is compiled again");
        Expect(SavePipelineArchive(second), "a start that adds nothing cannot save");
        Expect(Segments(directory).size() == 1, "a start that adds nothing writes a segment");
    }
    {
        PipelineArchive third;
        PipelineArchive fourth;
        OpenPipelineArchive(third, device, directory);
        OpenPipelineArchive(fourth, device, directory);
        Expect(AddCompute(third, device, 5) == 1, "a new compute pipeline is not added to a loaded archive");
        Expect(AddCompute(fourth, device, 7) == 1, "a second device does not add its pipeline");
        Expect(SavePipelineArchive(third) && SavePipelineArchive(fourth), "two devices of one start cannot save");
        Expect(Segments(directory).size() == 3, "two devices of one start do not write a segment each");
        const auto thirds = ArchiverFoldersOf(third, "the third start");
        const auto fourths = ArchiverFoldersOf(fourth, "a second device");
        folders.insert(folders.end(), thirds.begin(), thirds.end());
        folders.insert(folders.end(), fourths.begin(), fourths.end());
    }
    ExpectRemoved(folders);
}

void ManySegmentsKeepTheNewest(id<MTLDevice> device, const std::filesystem::path& directory) {
    const auto kept = Segments(directory);
    Expect(!kept.empty(), "no segment to copy");
    const auto extra = PipelineArchiveSegments + 2 - kept.size();
    for (std::size_t copy = 0; copy < extra; ++copy) std::filesystem::copy_file(kept.front(), directory / ("0-copy-" + std::to_string(copy) + ".metallib"));
    Expect(Segments(directory).size() == PipelineArchiveSegments + 2, "the copies are not in place");
    PipelineArchive opened;
    OpenPipelineArchive(opened, device, directory);
    const auto left = Segments(directory);
    Expect(left.size() == PipelineArchiveSegments, std::to_string(left.size()) + " segments are left after a start that found " + std::to_string(PipelineArchiveSegments + 2));
    for (const auto& segment : kept) Expect(std::find(left.begin(), left.end(), segment) != left.end(), "a start drops the newer segment " + segment.string());
    Expect(!std::filesystem::exists(directory / "0-copy-0.metallib") && !std::filesystem::exists(directory / "0-copy-1.metallib"), "a start keeps the oldest segments past the limit");
    Expect(AddCompute(opened, device, 3) == 0 && AddCompute(opened, device, 7) == 0, "a start loses a pipeline of a newer segment");
}

void EachSaveWritesANewSegment(id<MTLDevice> device, const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> written;
    std::uint64_t started = 0;
    {
        PipelineArchive archive;
        OpenPipelineArchive(archive, device, directory);
        for (std::uint32_t save = 0; save < 4; ++save) {
            id<MTLBinaryArchive> before = archive.own;
            const auto path = archive.ownPath;
            Expect(AddCompute(archive, device, 61 + save) == 1 && AddRender(archive, device, 61 + save) == 1, "save " + std::to_string(save) + " does not add its pipelines");
            Expect(SavePipelineArchive(archive), "save " + std::to_string(save) + " fails");
            const auto& record = archive.lastSave;
            Expect(archive.saves == save + 1 && record.written && record.error.empty(), "save " + std::to_string(save) + " is not recorded as written");
            Expect(record.pipelines == 2 && record.thread != 0 && record.startUs != 0, "save " + std::to_string(save) + " records " + std::to_string(record.pipelines) + " pipelines, thread " + std::to_string(record.thread) + ", start " + std::to_string(record.startUs));
            Expect(record.bytes != 0 && record.bytes == std::filesystem::file_size(path), "save " + std::to_string(save) + " records " + std::to_string(record.bytes) + " bytes for its segment");
            Expect(save == 0 || record.startUs >= started, "save " + std::to_string(save) + " starts before the save before it");
            started = record.startUs;
            Expect(archive.own != nil && archive.own != before && archive.ownPath != path, "save " + std::to_string(save) + " keeps adding to the archive it saved");
            Expect([archive.lookup containsObject:before], "save " + std::to_string(save) + " drops the archive it saved from the lookup");
            for (const auto& earlier : written) Expect(std::filesystem::exists(earlier), "save " + std::to_string(save) + " removes the segment " + earlier.string());
            written.push_back(path);
            Expect(Segments(directory).size() == written.size(), "save " + std::to_string(save) + " does not write one new segment");
            Expect(AddCompute(archive, device, 61 + save) == 0, "save " + std::to_string(save) + " loses a pipeline it saved");
        }
    }
    PipelineArchive next;
    OpenPipelineArchive(next, device, directory);
    for (std::uint32_t save = 0; save < 4; ++save) Expect(AddCompute(next, device, 61 + save) == 0 && AddRender(next, device, 61 + save) == 0, "the next start loses a pipeline of save " + std::to_string(save));
}

std::string StartOf(pid_t pid) {
    int name[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(pid)};
    kinfo_proc info{};
    std::size_t size = sizeof(info);
    Expect(sysctl(name, 4, &info, &size, nullptr, 0) == 0 && size != 0, "cannot read the start time of process " + std::to_string(pid));
    return std::to_string(info.kp_proc.p_starttime.tv_sec) + "-" + std::to_string(info.kp_proc.p_starttime.tv_usec);
}

pid_t Spawn(const std::vector<std::string>& arguments) {
    std::vector<char*> argv;
    for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    pid_t child = 0;
    Expect(posix_spawn(&child, argv[0], nullptr, nullptr, argv.data(), environ) == 0, "cannot start " + arguments.front());
    return child;
}

int Reap(pid_t child) {
    int status = 0;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

void Plant(const std::filesystem::path& folder, const std::filesystem::path& journal) {
    std::filesystem::create_directories(folder / "air64");
    std::ofstream(folder / "PersistentState") << "decoy";
    std::ofstream(journal) << folder.filename().string() << '\n';
}

void AbandonedFoldersAreReclaimed() {
    const auto directory = GpuArchiverDirectory();
    Expect(!directory.empty(), "no Apple archiver directory");
    const auto gone = Spawn({"/usr/bin/true"});
    Expect(Reap(gone) == 0, "/usr/bin/true failed");
    const auto tag = std::to_string(getpid());
    const auto abandoned = directory / ("gpuarchiver-aps5test-abandoned-" + tag);
    const auto abandonedJournal = directory / (".aps5-owned-" + std::to_string(gone) + "-0-0");
    const auto live = directory / ("gpuarchiver-aps5test-live-" + tag);
    const auto liveJournal = directory / (".aps5-owned-" + tag + "-" + StartOf(getpid()));
    const auto reused = directory / ("gpuarchiver-aps5test-reused-" + tag);
    const auto reusedJournal = directory / (".aps5-owned-" + tag + "-1-0");
    Plant(abandoned, abandonedJournal);
    Plant(live, liveJournal);
    Plant(reused, reusedJournal);
    { GpuArchiverClaim first; }
    const bool abandonedGone = !std::filesystem::exists(abandoned) && !std::filesystem::exists(abandonedJournal);
    const bool reusedGone = !std::filesystem::exists(reused) && !std::filesystem::exists(reusedJournal);
    const bool liveKept = std::filesystem::exists(live) && std::filesystem::exists(liveJournal);
    std::error_code ignored;
    for (const auto& path : {abandoned, live, reused}) std::filesystem::remove_all(path, ignored);
    for (const auto& path : {abandonedJournal, liveJournal, reusedJournal}) std::filesystem::remove(path, ignored);
    Expect(abandonedGone, "the folder a finished process recorded as its own is left");
    Expect(reusedGone, "the folder recorded by an earlier process with this process's number is left");
    Expect(liveKept, "the folder a running process records as its own is removed");
}

int ArchiveChild(id<MTLDevice> device, const std::filesystem::path& directory, std::uint32_t factor, const std::filesystem::path& report) {
    std::vector<std::filesystem::path> made;
    {
        PipelineArchive archive;
        OpenPipelineArchive(archive, device, directory);
        Expect(AddCompute(archive, device, factor) == 1, "a child's compute pipeline is not added");
        made = RecordedArchiverFolders(archive);
    }
    std::ofstream out(report);
    for (const auto& folder : made) out << folder.string() << '\n';
    return 0;
}

void ConcurrentStartsRemoveTheirOwn(const std::string& self, const std::filesystem::path& directory) {
    constexpr int Children = 3;
    std::vector<pid_t> children;
    std::vector<std::filesystem::path> reports;
    for (int child = 0; child < Children; ++child) {
        reports.push_back(directory / ("report-" + std::to_string(child)));
        children.push_back(Spawn({self, "--archive-child", (directory / ("child-" + std::to_string(child))).string(), std::to_string(11 + 2 * child), reports.back().string()}));
    }
    for (const auto child : children) Expect(Reap(child) == 0, "a child that builds a pipeline failed");
    const auto archiver = GpuArchiverDirectory();
    for (int child = 0; child < Children; ++child) {
        std::ifstream in(reports[child]);
        int count = 0;
        for (std::string line; std::getline(in, line); ++count) Expect(!std::filesystem::exists(line), "child " + std::to_string(child) + " left its archiver folder " + line);
        std::error_code failed;
        for (std::filesystem::directory_iterator it(archiver, failed), end; !failed && it != end; it.increment(failed))
            Expect(!it->path().filename().string().starts_with(".aps5-owned-" + std::to_string(children[child]) + "-"), "child " + std::to_string(child) + " left its journal");
    }
}

constexpr std::string_view Identifier = "org.anyps5.pipelinearchivetest.run";

std::filesystem::path OwnExecutable() {
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    Expect(_NSGetExecutablePath(path.data(), &size) == 0, "no path of this program");
    return std::filesystem::canonical(path.c_str());
}

std::filesystem::path CacheRoot() {
    char cache[1024] = {};
    Expect(confstr(_CS_DARWIN_USER_CACHE_DIR, cache, sizeof(cache)) != 0 && cache[0] != '\0', "no cache directory");
    return cache;
}

void RemoveLeftoversOfFinishedRuns(const std::filesystem::path& directory, std::string_view extension) {
    std::error_code failed;
    std::vector<std::filesystem::path> finished;
    for (std::filesystem::directory_iterator it(directory, failed), end; !failed && it != end; it.increment(failed)) {
        const auto name = it->path().filename().string();
        if (!name.starts_with(Identifier) || !name.ends_with(extension) || name.size() <= Identifier.size() + extension.size()) continue;
        const auto number = name.substr(Identifier.size(), name.size() - Identifier.size() - extension.size());
        if (number.size() > 9 || number.find_first_not_of("0123456789") != std::string::npos) continue;
        const auto pid = static_cast<pid_t>(std::stol(number));
        if (pid > 0 && kill(pid, 0) != 0 && errno == ESRCH) finished.push_back(it->path());
    }
    for (const auto& leftover : finished) std::filesystem::remove_all(leftover, failed);
}

int RunUnderOwnIdentifier() {
    RemoveLeftoversOfFinishedRuns(CacheRoot(), "");
    RemoveLeftoversOfFinishedRuns(std::filesystem::temp_directory_path(), ".app");
    const auto identifier = std::string(Identifier) + std::to_string(getpid());
    const auto bundle = std::filesystem::temp_directory_path() / (identifier + ".app");
    const auto contents = bundle / "Contents";
    const auto program = contents / "MacOS" / "archive-test";
    const auto cache = CacheRoot() / identifier;
    std::error_code ignored;
    std::filesystem::remove_all(bundle, ignored);
    std::filesystem::create_directories(program.parent_path());
    std::filesystem::copy_file(OwnExecutable(), program);
    std::ofstream(contents / "Info.plist") << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict><key>CFBundleIdentifier</key><string>" << identifier << "</string><key>CFBundleExecutable</key><string>archive-test</string><key>CFBundlePackageType</key><string>APPL</string></dict></plist>\n";
    const auto result = Reap(Spawn({program.string(), "--inside", identifier}));
    const bool used = std::filesystem::exists(cache);
    std::filesystem::remove_all(bundle, ignored);
    std::filesystem::remove_all(cache, ignored);
    if (result != 0) return result;
    Expect(used, "the run does not keep its Metal cache under its own identifier");
    Expect(!std::filesystem::exists(cache), "the run leaves its Metal cache");
    return 0;
}

void NoDirectoryKeepsNothing(id<MTLDevice> device) {
    Expect(PipelineArchiveDirectory(device).empty(), "the archive has a directory with ANYPS5_NO_SHADER_CACHE set");
    PipelineArchive none;
    OpenPipelineArchive(none, device, {});
    Expect(none.own == nil, "an archive opens without a directory");
    Expect(AddCompute(none, device, 3) == 0, "a pipeline is added without a directory");
    Expect(SavePipelineArchive(none), "an archive without a directory cannot save");
}

}

int main(int argc, char** argv) {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (device == nil) {
        std::puts("metal pipeline archive: no Metal device");
        return 77;
    }
    if (argc == 5 && std::string(argv[1]) == "--archive-child") {
        try {
            @autoreleasepool {
                return ArchiveChild(device, argv[2], static_cast<std::uint32_t>(std::stoul(argv[3])), argv[4]);
            }
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    if (argc != 3 || std::string(argv[1]) != "--inside") {
        try {
            return RunUnderOwnIdentifier();
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    const auto directory = std::filesystem::temp_directory_path() / ("anyps5-metal-pipeline-archive-" + std::to_string(getpid()));
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    int result = 0;
    try {
        @autoreleasepool {
            Expect(NSBundle.mainBundle.bundleIdentifier != nil && std::string(NSBundle.mainBundle.bundleIdentifier.UTF8String) == argv[2], "the run does not have its own identifier");
            AbandonedFoldersAreReclaimed();
            WaitersGetTheirTurn();
            PipelinesAreKeptAcrossStarts(device, directory);
            ManySegmentsKeepTheNewest(device, directory);
            EachSaveWritesANewSegment(device, directory / "each-save");
            FailedAddsReleaseTheirSide(device, directory / "failed-add");
            FailedSaveStartsANewArchive(device, directory / "failed");
            HarvestBesideSaves(device, directory / "harvest");
            std::filesystem::create_directories(directory);
            ConcurrentStartsRemoveTheirOwn(argv[0], directory);
            NoDirectoryKeepsNothing(device);
        }
        std::puts("metal pipeline archive: passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    std::filesystem::remove_all(directory, ignored);
    return result;
}
