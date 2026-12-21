#include "HostImportFailure.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestBufferMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "MetalBufferDouble.hpp"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {

using namespace AgcDriver::Graphics;

enum class Step { None, Create, Allocate, Bind, Import };

struct Probe {
    PFN_vkGetDeviceProcAddr backend = nullptr;
    Step fail = Step::None;
    VkResult result = VK_SUCCESS;
    unsigned injected = 0;
    unsigned invalid = 0;
    std::set<VkBuffer> buffers;
    std::set<VkDeviceMemory> memories;
};

Probe probe;

VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice device, const VkBufferCreateInfo* info, const VkAllocationCallbacks* allocator, VkBuffer* buffer) {
    if (probe.fail == Step::Create) {
        probe.fail = Step::None;
        ++probe.injected;
        *buffer = reinterpret_cast<VkBuffer>(std::uintptr_t{0xdeadbeef});
        return probe.result;
    }
    const auto result = reinterpret_cast<PFN_vkCreateBuffer>(probe.backend(device, "vkCreateBuffer"))(device, info, allocator, buffer);
    if (result == VK_SUCCESS) probe.buffers.insert(*buffer);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* allocator, VkDeviceMemory* memory) {
    if (probe.fail == Step::Allocate) {
        probe.fail = Step::None;
        ++probe.injected;
        *memory = reinterpret_cast<VkDeviceMemory>(std::uintptr_t{0xdeadbeef});
        return probe.result;
    }
    const auto result = reinterpret_cast<PFN_vkAllocateMemory>(probe.backend(device, "vkAllocateMemory"))(device, info, allocator, memory);
    if (result == VK_SUCCESS) probe.memories.insert(*memory);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL BindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset) {
    if (probe.fail == Step::Bind) {
        probe.fail = Step::None;
        ++probe.injected;
        return probe.result;
    }
    return reinterpret_cast<PFN_vkBindBufferMemory>(probe.backend(device, "vkBindBufferMemory"))(device, buffer, memory, offset);
}

VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* allocator) {
    if (probe.buffers.erase(buffer) != 1) {
        ++probe.invalid;
        return;
    }
    reinterpret_cast<PFN_vkDestroyBuffer>(probe.backend(device, "vkDestroyBuffer"))(device, buffer, allocator);
}

VKAPI_ATTR void VKAPI_CALL FreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* allocator) {
    if (probe.memories.erase(memory) != 1) {
        ++probe.invalid;
        return;
    }
    reinterpret_cast<PFN_vkFreeMemory>(probe.backend(device, "vkFreeMemory"))(device, memory, allocator);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice device, const char* name) {
    if (std::strcmp(name, "vkCreateBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(CreateBuffer);
    if (std::strcmp(name, "vkAllocateMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(AllocateMemory);
    if (std::strcmp(name, "vkBindBufferMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(BindBufferMemory);
    if (std::strcmp(name, "vkDestroyBuffer") == 0) return reinterpret_cast<PFN_vkVoidFunction>(DestroyBuffer);
    if (std::strcmp(name, "vkFreeMemory") == 0) return reinterpret_cast<PFN_vkVoidFunction>(FreeMemory);
    return probe.backend(device, name);
}

constexpr std::size_t Alignment = 65536;
constexpr std::size_t Bytes = 4096;

class Heap {
public:
    Heap() {
        data = static_cast<std::byte*>(std::aligned_alloc(Alignment, Alignment));
        Require(data != nullptr, "cannot allocate the host import failure heap");
        std::memset(data, 0x37, Alignment);
        GuestAllocations::Mutation().Add(data, Alignment, true, true, true);
    }

    ~Heap() {
        GuestAllocations::Mutation().Remove(data);
        std::free(data);
    }

    std::byte* Data() const { return data; }
    std::uint64_t Address() const { return reinterpret_cast<std::uintptr_t>(data); }

private:
    std::byte* data = nullptr;
};


}

void AgcDriver::Tests::RunHostImportFailureTests(const Graphics::Context& original, bool native) {
    unsigned failures = 0;
#ifdef __APPLE__
    const auto steps = native ? std::vector<Step>{Step::Import} : std::vector<Step>{Step::Create, Step::Allocate, Step::Bind};
#else
    const auto steps = std::vector<Step>{Step::Create, Step::Allocate, Step::Bind};
#endif
    for (const auto step : steps) {
        for (const auto result : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
            Heap heap;
            std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
            ClearHostImports(original.device);
            probe = {};
            probe.backend = original.deviceProc;
            probe.fail = step;
            probe.result = result;
            auto context = original;
            context.deviceProc = DeviceProc;
#ifdef __APPLE__
            const MockDeviceProcScope importProcs(native ? nullptr : DeviceProc);
            auto& injection = ImportFailures();
            const auto injectedBefore = injection.injected.load();
            const auto invalidBefore = injection.invalidReleases.load();
            if (step == Step::Import) injection.next.store(result);
#endif
            struct Cleanup {
                VkDevice device;
                ~Cleanup() { ClearHostImports(device); }
            } cleanup{context.device};
            SetImportWatch(context, ImportWatch::Unwatch);
            const HostImport* failed = nullptr;
            bool threw = false;
            try {
                failed = HostImportFor(context, heap.Address(), Bytes);
            } catch (const std::runtime_error&) {
                threw = true;
            }
#ifdef __APPLE__
            injection.next.store(VK_SUCCESS);
            probe.injected += injection.injected.load() - injectedBefore;
            probe.invalid += injection.invalidReleases.load() - invalidBefore;
#endif
            const bool rejected = failed == nullptr && probe.injected == 1 && ExistingHostImportFor(context, heap.Address(), Bytes) == nullptr && HostImportLiveBytes() == 0;
            const bool released = probe.buffers.empty() && probe.memories.empty();
            const auto invalid = probe.invalid;
            ClearHostImports(context.device);
            probe.fail = Step::None;
            const auto* recovered = HostImportFor(context, heap.Address(), Bytes);
            Require(recovered != nullptr && recovered->buffer != VK_NULL_HANDLE && recovered->memory != VK_NULL_HANDLE && recovered->address != 0, "host import retry failed");
            if (native) {
                Buffer readback(original, Bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
                std::memset(readback.Bytes().data(), 0, Bytes);
                CommandBatch batch(original);
                RecordMemoryBarrier(original, batch.Handle(), VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                CopyBuffer(original, batch.Handle(), recovered->buffer, heap.Address() - recovered->base, readback.Handle(), 0, Bytes);
                RecordMemoryBarrier(original, batch.Handle(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
                batch.SubmitAndWait();
                readback.Invalidate();
                Require(std::memcmp(heap.Data(), readback.Bytes().data(), Bytes) == 0, "host import retry returned incorrect GPU readback data");
            }
            ClearHostImports(context.device);
            const bool clean = probe.buffers.empty() && probe.memories.empty() && HostImportLiveBytes() == 0;
            std::printf("host import step=%u result=%d injected=%u rejected=%u threw=%u invalid releases=%u failure cleaned=%u retry cleaned=%u readbacks=%u\n", static_cast<unsigned>(step), static_cast<int>(result), probe.injected, rejected, threw, invalid, released, clean, native ? 1u : 0u);
            if (!rejected || !released || !clean || invalid != 0 || probe.invalid != invalid) ++failures;
        }
    }
    Require(failures == 0, "failed host import creation released an undefined handle or leaked a resource");
}
