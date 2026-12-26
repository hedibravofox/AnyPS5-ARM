#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANOBJECTS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALVULKANOBJECTS_HPP

#include "prx/libSceAgcDriver/Execution/include/MetalBuffers.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompileBudget.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalLibraryStore.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalLoopGuard.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalPipelineArchive.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalSubmit.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanShaders.hpp"

#import <Metal/Metal.h>
#include <exception>
#include <thread>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" void* objc_autoreleasePoolPush(void);
extern "C" void objc_autoreleasePoolPop(void* pool);

namespace AgcDriver::Metal {

struct AutoreleaseScope {
    void* pool = objc_autoreleasePoolPush();
    AutoreleaseScope() = default;
    AutoreleaseScope(const AutoreleaseScope&) = delete;
    AutoreleaseScope& operator=(const AutoreleaseScope&) = delete;
    ~AutoreleaseScope() { objc_autoreleasePoolPop(pool); }
};

constexpr std::uint32_t QueueFamily = 0;
constexpr VkDeviceSize ResourceAlignment = BufferAlignment;

using Register = std::function<void(std::string_view, PFN_vkVoidFunction)>;

struct PhysicalDevice {
    id<MTLDevice> device = nil;
    id<MTLCounterSet> timestamps = nil;
    VkSampleCountFlags sampleCounts = VK_SAMPLE_COUNT_1_BIT;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceMemoryProperties memory{};
};

struct Queue;

struct ArgumentChunk;

struct ArgumentArena {
    static constexpr NSUInteger ChunkBytes = 4u << 20u;
    std::mutex mutex;
    std::vector<id<MTLBuffer>> free;
    std::uint64_t bytes = 0;
    std::shared_ptr<ArgumentChunk> current;
};

struct ArgumentChunk {
    std::shared_ptr<ArgumentArena> arena;
    id<MTLBuffer> buffer = nil;
    std::byte* contents = nullptr;
    NSUInteger used = 0;
    ~ArgumentChunk() {
        std::lock_guard lock(arena->mutex);
        arena->free.push_back(buffer);
    }
};

struct Device;

struct GuardedProgram {
    std::string name;
    std::vector<std::uint32_t> lines;
};

struct LoopGuard {
    std::uint32_t rounds = 0;
    id<MTLBuffer> report = nil;
    std::mutex mutex;
    std::vector<GuardedProgram> programs;
    std::unordered_map<std::string, std::string> guarded;
    std::atomic<bool> raised{false};
    void Open(Device& device);
    std::string Guard(const std::string& source, const std::string& name);
    bool Stopped();
    void Close();
    std::string Message();
};

struct Device {
    std::shared_ptr<std::atomic<std::uint64_t>> commandScratch = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::shared_ptr<std::atomic<std::uint64_t>> livePipelines = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::atomic<std::uint64_t> sourceLibraries{0};
    std::atomic<std::uint64_t> librarySourceBytes{0};
    PhysicalDevice* physical = nullptr;
    id<MTLDevice> metal = nil;
    id<MTLCommandQueue> commands = nil;
    id<MTLResidencySet> residency = nil;
    std::shared_ptr<ArgumentArena> arguments = std::make_shared<ArgumentArena>();
    PipelineArchive pipelines;
    LibraryStore store;
    LoopGuard loopGuard;
    std::unique_ptr<Queue> queue;
    std::mutex residencyMutex;
    std::mutex libraryMutex;
    std::unordered_map<std::string, id<MTLLibrary>> libraries;
    CompileBudget compileBudget;
    std::unordered_map<std::string, id<MTLRenderPipelineState>> clearPipelines;
    id<MTLDepthStencilState> noDepthStencil = nil;
    id<MTLBuffer> fanPattern = nil;
    NSUInteger fanTriangles = 0;
    std::array<id<MTLComputePipelineState>, 3> fanKernels{};
    id<MTLComputePipelineState> rectKernel = nil;
    id<MTLFence> order = nil;
    std::mutex depthStencilMutex;
    std::unordered_map<std::string, id<MTLDepthStencilState>> depthStencilStates;
    bool residencyDirty = false;
    void MakeResident(id<MTLAllocation> allocation);
    void Evict(id<MTLAllocation> allocation);
    void CommitResidency();
};

struct Semaphore;
struct Fence;

struct SemaphorePoint {
    Semaphore* semaphore = nullptr;
    std::uint64_t value = 0;
};

struct HostPoint {
    id<MTLEvent> event = nil;
    std::uint64_t value = 0;
    std::shared_ptr<std::atomic<bool>> done;
    bool Signaled() const { return done == nullptr || done->load(std::memory_order_acquire); }
};

struct Submission {
    id<MTLCommandBuffer> commands = nil;
    std::vector<id<MTLCommandBuffer>> parts;
    std::vector<SemaphorePoint> waits;
    std::vector<SemaphorePoint> signals;
    HostPoint written;
};

struct HostOrder {
    id<MTLSharedEvent> event = nil;
    std::uint64_t value = 0;
    id<MTLEvent> sync = nil;
    std::uint64_t syncValue = 0;
    std::uint64_t splits = 0;
    std::uint64_t unsplit = 0;
    std::uint64_t covered = 0;
    std::atomic<std::uint64_t> parked{0};
    std::vector<HostPoint> ends;
    std::vector<HostPoint> submitted;
    std::uint64_t labels = 0;
    std::uint64_t ordered = 0;
    std::uint64_t orderedAfterLabel = 0;
    std::uint64_t awaited = 0;
    std::uint64_t submissions = 0;
    std::chrono::steady_clock::time_point reported = std::chrono::steady_clock::now();
    static bool Counted();
    HostPoint NextEnd(id<MTLDevice> metal);
    void Report();
    ~HostOrder();
};

struct SubmitProgress {
    std::mutex mutex;
    std::condition_variable changed;
    std::uint64_t submitted = 0;
    std::uint64_t reached = 0;
    std::set<std::uint64_t> early;
    std::optional<std::string> failure;
    std::uint64_t Take();
    void Land(std::uint64_t serial);
    void Fail(const std::string& reason);
};

struct Queue {
    Device* device = nullptr;
    std::mutex mutex;
    HostOrder host;
    std::mutex heldMutex;
    std::deque<Submission> held;
    struct Flight {
        std::mutex mutex;
        std::condition_variable landed;
        std::uint64_t count = 0;
        std::uint64_t held = 0;
        std::atomic<bool> lost{false};
    };
    std::shared_ptr<Flight> flight = std::make_shared<Flight>();
    std::shared_ptr<SubmitProgress> progress = std::make_shared<SubmitProgress>();
    struct Job {
        std::function<void()> run;
        Fence* fence = nullptr;
        std::uint64_t* serial = nullptr;
    };
    std::mutex resolveMutex;
    std::mutex jobsMutex;
    std::recursive_mutex inlineMutex;
    std::uint64_t enqueued = 0;
    std::uint64_t encoded = 0;
    std::condition_variable jobsWake;
    std::condition_variable jobsSpace;
    std::condition_variable jobsIdle;
    std::deque<Job> jobs;
    bool jobRunning = false;
    bool jobsStop = false;
    std::exception_ptr failure;
    std::atomic<bool> failed{false};
    std::thread encoder;
    void Submit(Submission submission);
    void CommitReady();
    std::uint64_t Enqueue(Job job);
    void Drain();
    void WaitEncoded(std::uint64_t through);
    void RethrowFailure();
    void StopEncoder();
    void RunEncoder();
    ~Queue();
};

struct DeviceMemory {
    id<MTLHeap> heap = nil;
    id<MTLBuffer> buffer = nil;
    VkDeviceSize size = 0;
    std::uint32_t type = 0;
    std::uint64_t address = 0;
    std::byte* contents = nullptr;
    bool imported = false;
};

struct Buffer {
    VkDeviceSize size = 0;
    VkBufferUsageFlags usage = 0;
    DeviceMemory* memory = nullptr;
    VkDeviceSize offset = 0;
};

struct Image {
    MTLTextureDescriptor* descriptor = nil;
    id<MTLTexture> texture = nil;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent3D extent{};
    std::uint32_t levels = 1;
    std::uint32_t layers = 1;
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkImageTiling tiling = VK_IMAGE_TILING_OPTIMAL;
    DeviceMemory* memory = nullptr;
    VkDeviceSize offset = 0;
};

struct ImageView {
    id<MTLTexture> texture = nil;
    id<MTLTexture> attachment = nil;
    Image* image = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageSubresourceRange range{};
    VkImageType type = VK_IMAGE_TYPE_2D;
    VkExtent3D extent{};
    std::uint32_t samples = 1;
};

struct Sampler {
    id<MTLSamplerState> state = nil;
};

struct QueryPool {
    VkQueryType type = VK_QUERY_TYPE_OCCLUSION;
    std::uint32_t count = 0;
    id<MTLBuffer> results = nil;
    id<MTLCounterSampleBuffer> samples = nil;
    std::mutex mutex;
    std::vector<id<MTLCommandBuffer>> writers;
    std::atomic<std::uint64_t> queued{0};
};

struct Fence {
    std::mutex mutex;
    std::condition_variable changed;
    bool signaled = false;
    std::uint64_t pending = 0;
};

struct SemaphoreProgress {
    std::mutex mutex;
    std::condition_variable changed;
    std::uint64_t completed = 0;
    void Reach(std::uint64_t value);
    std::uint64_t Completed();
};

struct Semaphore {
    id<MTLSharedEvent> event = nil;
    std::shared_ptr<SemaphoreProgress> progress = std::make_shared<SemaphoreProgress>();
    bool timeline = false;
    std::uint64_t binaryValue = 0;
    std::uint64_t committedSignal = 0;
};

struct ShaderModule {
    std::vector<std::uint32_t> words;
};

struct SetLayout {
    std::vector<ShaderBinding> bindings;
    std::uint32_t slots = 0;
    bool push = false;
    bool variable = false;
    bool buffers = false;
    std::uint32_t sizesSlot = 0;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> immutable;
    const ShaderBinding* Find(std::uint32_t binding) const;
    void WriteImmutable(std::uint64_t* slots) const {
        for (const auto& [slot, sampler] : immutable) slots[slot] = sampler;
    }
};

struct SetLayoutHandle {
    std::shared_ptr<const SetLayout> layout;
};

struct PipelineLayout {
    std::vector<SetLayout> sets;
    std::uint32_t pushBytes = 0;
};

constexpr std::uint32_t VertexBufferBase = 9;
constexpr std::uint32_t MaxVertexBindings = 21;
constexpr std::uint32_t TessellatedVertexBindings = 14;

struct Pipeline {
    std::shared_ptr<Pipeline> self;
    std::shared_ptr<std::atomic<std::uint64_t>> live;
    Pipeline() = default;
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;
    ~Pipeline() {
        if (live != nullptr) live->fetch_sub(1, std::memory_order_relaxed);
    }
    void CountIn(const std::shared_ptr<std::atomic<std::uint64_t>>& counter) {
        counter->fetch_add(1, std::memory_order_relaxed);
        live = counter;
    }
    VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
    id<MTLComputePipelineState> compute = nil;
    MTLSize workgroup{1, 1, 1};
    id<MTLRenderPipelineState> render = nil;
    MTLPrimitiveType primitive = MTLPrimitiveTypeTriangle;
    bool fan = false;
    bool rectList = false;
    MTLCullMode cull = MTLCullModeNone;
    MTLWinding winding = MTLWindingCounterClockwise;
    MTLTriangleFillMode fill = MTLTriangleFillModeFill;
    MTLDepthClipMode clip = MTLDepthClipModeClip;
    bool depthBias = false;
    float biasConstant = 0.0f;
    float biasSlope = 0.0f;
    float biasClamp = 0.0f;
    bool hasDepthStencil = false;
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    std::array<float, 4> blendConstants{};
    std::vector<VkViewport> viewports;
    std::vector<VkRect2D> scissors;
    std::uint32_t dynamic = 0;
    std::uint32_t samples = 1;
    bool stagesVertex = false;
    bool stagesFragment = false;
    bool tessellation = false;
    std::array<id<MTLComputePipelineState>, 3> vertexKernels{};
    id<MTLComputePipelineState> controlKernel = nil;
    std::uint32_t inputControlPoints = 0;
    std::uint32_t outputControlPoints = 0;
    NSUInteger vertexStride = 0;
    NSUInteger controlStride = 0;
    NSUInteger patchStride = 0;
    NSUInteger controlGroup = 0;
    NSUInteger factorBytes = 0;
    bool drawStores = true;
    bool tessellationStores = true;
};

enum DynamicBit : std::uint32_t {
    DynamicViewport = 1u << 0u,
    DynamicScissor = 1u << 1u,
    DynamicStencilReference = 1u << 2u,
    DynamicDepthBias = 1u << 3u,
    DynamicStencilCompareMask = 1u << 4u,
    DynamicStencilWriteMask = 1u << 5u,
    DynamicDepthBounds = 1u << 6u,
    DynamicBlendConstants = 1u << 7u,
};

struct DescriptorSet;

struct DescriptorPool {
    id<MTLBuffer> storage = nil;
    std::byte* contents = nullptr;
    NSUInteger capacity = 0;
    NSUInteger used = 0;
    bool freeable = false;
    std::multimap<NSUInteger, NSUInteger> released;
    std::unordered_set<DescriptorSet*> sets;
};

struct DescriptorSet {
    DescriptorPool* pool = nullptr;
    std::shared_ptr<const SetLayout> layout;
    NSUInteger offset = 0;
    NSUInteger bytes = 0;
    std::uint32_t count = 0;
    std::uint64_t* slots = nullptr;
    std::uint32_t* sizes = nullptr;
};

struct CommandBuffer;

struct CommandPool {
    std::unordered_set<CommandBuffer*> buffers;
};

template <typename Object, typename Handle>
Object* As(Handle handle) {
    return reinterpret_cast<Object*>(handle);
}

template <typename Handle, typename Object>
Handle To(Object* object) {
    return reinterpret_cast<Handle>(object);
}

inline VkPipeline PublishPipeline(std::unique_ptr<Pipeline> pipeline) {
    auto* published = pipeline.get();
    published->self = std::move(pipeline);
    return To<VkPipeline>(published);
}

template <typename Struct>
const Struct* FindIn(const void* chain, VkStructureType type) {
    for (auto* item = static_cast<const VkBaseInStructure*>(chain); item != nullptr; item = item->pNext) {
        if (item->sType == type) return reinterpret_cast<const Struct*>(item);
    }
    return nullptr;
}

template <typename Struct>
Struct* FindOut(void* chain, VkStructureType type) {
    for (auto* item = static_cast<VkBaseOutStructure*>(chain); item != nullptr; item = item->pNext) {
        if (item->sType == type) return reinterpret_cast<Struct*>(item);
    }
    return nullptr;
}

MTLPixelFormat PixelFormatOf(VkFormat format);
VkFormatFeatureFlags ImageFeaturesOf(const PhysicalDevice& physical, VkFormat format);
void RegisterImageFunctions(const Register& use);
void RegisterGraphicsFunctions(const Register& use);
void RegisterPresentFunctions(const Register& use);
bool DepthOrStencil(MTLPixelFormat format);
bool IntegerFormat(VkFormat format);
VkDeviceSize HostPageSize();
ShaderRequest RequestFor(const VkPipelineShaderStageCreateInfo& stage, const PipelineLayout& layout);
id<MTLFunction> TranslatedFunction(Device& device, const ShaderRequest& request, MTLSize* workgroup, std::size_t* sourceBytes = nullptr);
std::uint64_t TextureDescriptor(VkImageView view);
std::uint64_t SamplerDescriptor(VkSampler sampler);
void SignalFence(Fence* fence);
void RegisterMemoryFunctions(const Register& use);
void RegisterSubmitFunctions(const Register& use);
void RegisterPipelineFunctions(const Register& use);
void RegisterCommandFunctions(const Register& use);
id<MTLLibrary> CompileLibrary(Device& device, const std::string& source, const std::string& name = "driver");
VkResult SettleQueue(Queue& queue);
void WriteDescriptors(const SetLayout& layout, std::uint64_t* slots, std::uint32_t* sizes, const VkWriteDescriptorSet& write);

}

#endif
