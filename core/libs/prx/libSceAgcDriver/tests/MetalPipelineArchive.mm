#include "prx/libSceAgcDriver/Execution/include/MetalPipelineArchive.hpp"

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
#include <system_error>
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

std::vector<std::filesystem::path> ArchiverFoldersOf(const PipelineArchive& archive, const char* start) {
    Expect(!archive.archivers.empty(), std::string(start) + " records no Apple archiver folder");
    for (const auto& folder : archive.archivers) Expect(std::filesystem::is_directory(folder) && folder.filename().string().starts_with("gpuarchiver-"), std::string(start) + " records " + folder.string() + ", which is no Apple archiver folder");
    return archive.archivers;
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
        for (const auto& folder : thirds) Expect(std::find(fourths.begin(), fourths.end(), folder) == fourths.end(), "two archives of one start record one archiver folder");
        folders.insert(folders.end(), thirds.begin(), thirds.end());
        folders.insert(folders.end(), fourths.begin(), fourths.end());
    }
    ExpectRemoved(folders);
}

void ManySegmentsAreCompacted(id<MTLDevice> device, const std::filesystem::path& directory) {
    const auto kept = Segments(directory).front();
    for (int copy = 0; copy < 7; ++copy) std::filesystem::copy_file(kept, directory / ("0-copy-" + std::to_string(copy) + ".metallib"));
    Expect(Segments(directory).size() == 10, "the copies are not in place");
    {
        PipelineArchive compacting;
        OpenPipelineArchive(compacting, device, directory);
        Expect(compacting.compacting, "ten segments do not start a compaction");
        Expect(AddCompute(compacting, device, 3) == 1, "a compacting start does not keep a pipeline it finds");
        Expect(AddCompute(compacting, device, 7) == 1, "a compacting start does not keep a second pipeline it finds");
        Expect(SavePipelineArchive(compacting), "a compacting start cannot save");
        Expect(Segments(directory).size() == 1, "a compaction does not leave one segment");
    }
    PipelineArchive after;
    OpenPipelineArchive(after, device, directory);
    Expect(!after.compacting, "one segment starts a compaction");
    Expect(AddCompute(after, device, 3) == 0 && AddCompute(after, device, 7) == 0, "a compaction drops a pipeline its start built");
    Expect(AddCompute(after, device, 5) == 1, "a compaction keeps a pipeline its start did not build");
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
        made = ArchiverFoldersOf(archive, "a child");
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
        Expect(count != 0, "child " + std::to_string(child) + " recorded no archiver folder");
        std::error_code failed;
        for (std::filesystem::directory_iterator it(archiver, failed), end; !failed && it != end; it.increment(failed))
            Expect(!it->path().filename().string().starts_with(".aps5-owned-" + std::to_string(children[child]) + "-"), "child " + std::to_string(child) + " left its journal");
    }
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
    const auto directory = std::filesystem::temp_directory_path() / ("anyps5-metal-pipeline-archive-" + std::to_string(getpid()));
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    int result = 0;
    try {
        @autoreleasepool {
            AbandonedFoldersAreReclaimed();
            PipelinesAreKeptAcrossStarts(device, directory);
            ManySegmentsAreCompacted(device, directory);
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
