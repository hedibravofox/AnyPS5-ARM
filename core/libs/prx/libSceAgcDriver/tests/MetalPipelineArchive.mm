#include "prx/libSceAgcDriver/Execution/include/MetalPipelineArchive.hpp"

#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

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

std::filesystem::path ArchiverFolderOf(const PipelineArchive& archive, const char* start) {
    if (archive.archiver.empty()) {
        Expect(archive.archiverSettled.load(), std::string(start) + " leaves no Apple archiver folder to find");
        std::printf("metal pipeline archive: another process made an archiver folder at the same time as %s; its removal is not checked\n", start);
        return {};
    }
    Expect(std::filesystem::is_directory(archive.archiver) && archive.archiver.filename().string().starts_with("gpuarchiver-"), std::string(start) + " records no Apple archiver folder");
    return archive.archiver;
}

void ExpectRemoved(const std::vector<std::filesystem::path>& folders) {
    for (const auto& folder : folders) Expect(folder.empty() || !std::filesystem::exists(folder), "Apple's archiver folder " + folder.string() + " is left after its archive is released");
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
        folders.push_back(ArchiverFolderOf(first, "the first start"));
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
        folders.push_back(ArchiverFolderOf(third, "the third start"));
        folders.push_back(ArchiverFolderOf(fourth, "a second device"));
        Expect(folders[1].empty() || folders[1] != folders[2], "two archives of one start record one archiver folder");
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

void NoDirectoryKeepsNothing(id<MTLDevice> device) {
    Expect(PipelineArchiveDirectory(device).empty(), "the archive has a directory with ANYPS5_NO_SHADER_CACHE set");
    PipelineArchive none;
    OpenPipelineArchive(none, device, {});
    Expect(none.own == nil, "an archive opens without a directory");
    Expect(AddCompute(none, device, 3) == 0, "a pipeline is added without a directory");
    Expect(SavePipelineArchive(none), "an archive without a directory cannot save");
}

}

int main() {
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (device == nil) {
        std::puts("metal pipeline archive: no Metal device");
        return 77;
    }
    const auto directory = std::filesystem::temp_directory_path() / ("anyps5-metal-pipeline-archive-" + std::to_string(getpid()));
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    int result = 0;
    try {
        @autoreleasepool {
            PipelinesAreKeptAcrossStarts(device, directory);
            ManySegmentsAreCompacted(device, directory);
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
