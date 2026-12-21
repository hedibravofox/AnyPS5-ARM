#include "prx/libSceAgcDriver/Execution/include/MetalLibraryStore.hpp"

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
    if (!condition) throw std::runtime_error("metal library store: " + what);
}

MTLCompileOptions* Options() API_AVAILABLE(macos(15.0)) {
    MTLCompileOptions* options = [MTLCompileOptions new];
    options.languageVersion = MTLLanguageVersion3_2;
    options.mathMode = MTLMathModeSafe;
    options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;
    return options;
}

std::string KernelSource(std::uint32_t factor) {
    return "#include <metal_stdlib>\nusing namespace metal;\n"
           "kernel void main0(device uint* out [[buffer(0)]], uint i [[thread_position_in_grid]]) { out[i] = i * " + std::to_string(factor) + "u + uint(precise::exp(float(i)) * 8.0); }\n";
}

const std::string VertexSource = "#include <metal_stdlib>\nusing namespace metal;\n"
                                 "struct Out { float4 position [[position]]; float2 uv [[user(locn0)]]; };\n"
                                 "vertex Out main0(uint i [[vertex_id]]) { Out out; out.uv = float2((i << 1u) & 2u, i & 2u); out.position = float4(out.uv * 2.0 - 1.0, 0.0, 1.0); return out; }\n";
const std::string FragmentSource = "#include <metal_stdlib>\nusing namespace metal;\n"
                                   "struct In { float2 uv [[user(locn0)]]; };\n"
                                   "fragment float4 main0(In in [[stage_in]]) { return float4(precise::sin(in.uv.x * 7.0), in.uv.y, 0.25, 1.0); }\n";

id<MTLFunction> Compiled(LibraryStore& store, id<MTLDevice> device, const std::string& source) API_AVAILABLE(macos(15.0)) {
    NSError* error = nil;
    id<MTLLibrary> library = [device newLibraryWithSource:[NSString stringWithUTF8String:source.c_str()] options:Options() error:&error];
    Expect(library != nil, "a test library does not compile");
    id<MTLFunction> function = [library newFunctionWithName:@"main0" constantValues:[MTLFunctionConstantValues new] error:&error];
    Expect(function != nil, "a test library lacks main0");
    NoteCompiledFunction(store, function, LibraryStoreKey(source, Options()));
    return function;
}

std::vector<std::uint32_t> Computed(id<MTLDevice> device, id<MTLFunction> function) {
    NSError* error = nil;
    id<MTLComputePipelineState> state = [device newComputePipelineStateWithFunction:function error:&error];
    Expect(state != nil, "a compute pipeline does not build");
    id<MTLBuffer> out = [device newBufferWithLength:8 * sizeof(std::uint32_t) options:MTLResourceStorageModeShared];
    id<MTLCommandQueue> queue = [device newCommandQueue];
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
    [encoder setComputePipelineState:state];
    [encoder setBuffer:out offset:0 atIndex:0];
    [encoder dispatchThreads:MTLSizeMake(8, 1, 1) threadsPerThreadgroup:MTLSizeMake(8, 1, 1)];
    [encoder endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    const auto* values = static_cast<const std::uint32_t*>(out.contents);
    return {values, values + 8};
}

MTLRenderPipelineDescriptor* Render(id<MTLFunction> vertex, id<MTLFunction> fragment) {
    MTLRenderPipelineDescriptor* descriptor = [MTLRenderPipelineDescriptor new];
    descriptor.vertexFunction = vertex;
    descriptor.fragmentFunction = fragment;
    descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA16Float;
    return descriptor;
}

void SlicesOnlyFromFatArchives() {
    Expect(ArchiveLibrarySlice({}).empty(), "an empty archive gives a library");
    const std::vector<std::uint8_t> thin{0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 1};
    Expect(ArchiveLibrarySlice(thin).empty(), "a non-Metal fat header gives a library");
    std::vector<std::uint8_t> truncated{0xcb, 0xfe, 0xba, 0xbe, 0, 0, 0, 1, 0x01, 0, 0, 0x17, 0, 0, 0, 0, 0, 0, 0, 28, 0, 0, 0x10, 0, 0, 0, 0, 0};
    Expect(ArchiveLibrarySlice(truncated).empty(), "a slice past the end gives a library");
    truncated[22] = 0;
    truncated[23] = 1;
    truncated.push_back(0x4d);
    Expect(ArchiveLibrarySlice(truncated).size() == 1, "an in-bounds slice is not returned");
}

void LibrariesComeBackFromTheStore(id<MTLDevice> device, const std::filesystem::path& directory) API_AVAILABLE(macos(15.0)) {
    const auto kernel = KernelSource(5);
    std::vector<std::uint32_t> expected;
    {
        LibraryStore store;
        OpenLibraryStore(store, directory);
        Expect(StoredFunction(store, device, LibraryStoreKey(kernel, Options())) == nil, "an empty store gives a function");
        id<MTLFunction> computed = Compiled(store, device, kernel);
        expected = Computed(device, computed);
        MTLComputePipelineDescriptor* compute = [MTLComputePipelineDescriptor new];
        compute.computeFunction = computed;
        HarvestLibraries(store, device, compute);
        HarvestLibraries(store, device, compute);
        id<MTLFunction> vertex = Compiled(store, device, VertexSource);
        id<MTLFunction> fragment = Compiled(store, device, FragmentSource);
        NSError* error = nil;
        Expect([device newRenderPipelineStateWithDescriptor:Render(vertex, fragment) error:&error] != nil, "the render pipeline does not build from source");
        HarvestLibraries(store, device, Render(vertex, fragment));
        WaitForHarvests(store);
        const auto counts = CloseLibraryStore(store);
        Expect(counts.compiled == 3 && counts.stored == 3 && counts.failed == 0 && counts.loaded == 0, "the first start stored " + std::to_string(counts.stored) + " of " + std::to_string(counts.compiled) + " compiled libraries with " + std::to_string(counts.failed) + " failures");
    }
    LibraryStore store;
    OpenLibraryStore(store, directory);
    id<MTLFunction> computed = StoredFunction(store, device, LibraryStoreKey(kernel, Options()));
    Expect(computed != nil && computed.functionType == MTLFunctionTypeKernel, "the stored kernel does not come back");
    Expect(Computed(device, computed) == expected, "the stored kernel computes other values than the compiled one");
    id<MTLFunction> vertex = StoredFunction(store, device, LibraryStoreKey(VertexSource, Options()));
    id<MTLFunction> fragment = StoredFunction(store, device, LibraryStoreKey(FragmentSource, Options()));
    Expect(vertex != nil && vertex.functionType == MTLFunctionTypeVertex, "the stored vertex function does not come back as a vertex function");
    Expect(fragment != nil && fragment.functionType == MTLFunctionTypeFragment, "the stored fragment function does not come back as a fragment function");
    NSError* error = nil;
    Expect([device newRenderPipelineStateWithDescriptor:Render(vertex, fragment) error:&error] != nil, "the render pipeline does not build from stored functions");
    Expect(StoredFunction(store, device, LibraryStoreKey(KernelSource(6), Options())) == nil, "another source finds a stored library");
    MTLComputePipelineDescriptor* late = [MTLComputePipelineDescriptor new];
    late.computeFunction = Compiled(store, device, KernelSource(7));
    HarvestLibraries(store, device, late);
    const auto counts = CloseLibraryStore(store);
    Expect(counts.loaded == 3 && counts.compiled == 1 && counts.failed == 0, "the second start loaded " + std::to_string(counts.loaded) + " libraries with " + std::to_string(counts.failed) + " failures");
    Expect(counts.stored + counts.dropped == 1, "a harvest queued at close was neither stored nor left for a later start");
}

void DamagedFilesFallBack(id<MTLDevice> device, const std::filesystem::path& directory) API_AVAILABLE(macos(15.0)) {
    const auto key = LibraryStoreKey(KernelSource(5), Options());
    const auto file = directory / key.substr(0, 2) / (key + ".library");
    std::error_code failed;
    std::filesystem::resize_file(file, std::filesystem::file_size(file, failed) - 1, failed);
    Expect(!failed, "the stored file cannot be shortened");
    LibraryStore store;
    OpenLibraryStore(store, directory);
    Expect(StoredFunction(store, device, key) == nil, "a shortened file gives a function");
    Expect(CloseLibraryStore(store).failed == 1, "a shortened file is not counted as a failure");
}

void KeysFollowOptions() API_AVAILABLE(macos(15.0)) {
    MTLCompileOptions* relaxed = Options();
    relaxed.mathMode = MTLMathModeFast;
    Expect(LibraryStoreKey(KernelSource(5), Options()) != LibraryStoreKey(KernelSource(5), relaxed), "the key ignores the math mode");
    Expect(LibraryStoreKey(KernelSource(5), Options()) == LibraryStoreKey(KernelSource(5), Options()), "the key is not stable");
    Expect(LibraryStoreKey(KernelSource(5), Options()).size() == 32, "the key is not 32 hex digits");
}

int RunOnDevice() API_AVAILABLE(macos(15.0)) {
    KeysFollowOptions();
    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    if (device == nil) {
        std::printf("metal library store: no Metal device, skipped\n");
        return 0;
    }
    const auto directory = std::filesystem::temp_directory_path() / ("anyps5-library-store-" + std::to_string(getpid()));
    std::error_code failed;
    std::filesystem::remove_all(directory, failed);
    LibrariesComeBackFromTheStore(device, directory);
    DamagedFilesFallBack(device, directory);
    std::filesystem::remove_all(directory, failed);
    std::printf("metal library store: passed\n");
    return 0;
}

}

int main() {
    try {
        SlicesOnlyFromFatArchives();
        if (@available(macOS 15.0, *)) return RunOnDevice();
        std::printf("metal library store: needs macOS 15, skipped\n");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
