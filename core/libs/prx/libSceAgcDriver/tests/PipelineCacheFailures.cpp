#include "prx/libSceAgcDriver/Graphics/include/PipelineCache.hpp"
#include "prx/libSceAgcDriver/Graphics/src/MappedCacheFile.hpp"
#include "AllocationFailure.hpp"
#include "ShaderCacheDirectory.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace AgcDriver::Graphics;
using namespace std::chrono_literals;

namespace AgcDriver::Graphics {

std::uint64_t& DeviceProcLookups() {
    thread_local std::uint64_t count = 0;
    return count;
}

}

namespace {

void Check(bool value, const char* reason) {
    if (value) return;
    std::fprintf(stderr, "FAIL: %s\n", reason);
    std::fflush(stderr);
    std::_Exit(1);
}

std::mutex mutex;
std::condition_variable changed;
std::map<VkPipelineCache, std::vector<std::byte>> caches;
std::uintptr_t next = 1;
std::atomic<bool> armed{false};
std::atomic<bool> failStartup{false};
std::atomic<unsigned> queries{0};
std::atomic<unsigned> faults{0};
std::atomic<unsigned> creations{0};
std::size_t initialBytes = 64;

std::vector<std::byte> Payload() {
    std::vector<std::byte> bytes(initialBytes);
    const std::array<std::uint32_t, 4> header{32, VK_PIPELINE_CACHE_HEADER_VERSION_ONE, 13, 42};
    std::memcpy(bytes.data(), header.data(), sizeof(header));
    return bytes;
}

VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkPipelineCacheCreateInfo* info, const VkAllocationCallbacks*, VkPipelineCache* output) {
    std::lock_guard lock(mutex);
    *output = reinterpret_cast<VkPipelineCache>(next++);
    ++creations;
    if (info->initialDataSize != 0) {
        const auto* bytes = static_cast<const std::byte*>(info->pInitialData);
        caches[*output] = std::vector<std::byte>(bytes, bytes + info->initialDataSize);
    } else caches[*output] = Payload();
    if (failStartup.exchange(false)) {
        ++faults;
        AgcDriver::Tests::SetAllocationFailureCountdown(0);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkPipelineCache cache, const VkAllocationCallbacks*) {
    std::lock_guard lock(mutex);
    Check(caches.erase(cache) == 1, "destroyed an unknown cache");
    changed.notify_all();
}

VKAPI_ATTR VkResult VKAPI_CALL Merge(VkDevice, VkPipelineCache destination, std::uint32_t count, const VkPipelineCache* sources) {
    std::lock_guard lock(mutex);
    Check(count == 1, "expected one merge source");
    auto& merged = caches.at(destination);
    const auto& source = caches.at(sources[0]);
    if (merged.size() < source.size()) merged.resize(source.size());
    for (std::size_t index = 32; index < source.size(); ++index) {
        if (source[index] != std::byte{0}) merged[index] = source[index];
    }
    return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL Data(VkDevice, VkPipelineCache cache, std::size_t* size, void* output) {
    std::lock_guard lock(mutex);
    const auto& bytes = caches.at(cache);
    if (output != nullptr) {
        Check(*size >= bytes.size(), "cache snapshot buffer is too small");
        std::memcpy(output, bytes.data(), bytes.size());
    }
    *size = bytes.size();
    if (output == nullptr && armed && ++queries == 2) {
        armed = false;
        ++faults;
        changed.notify_all();
        AgcDriver::Tests::SetAllocationFailureCountdown(0);
    }
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Resolve(VkDevice, const char* name) {
    if (std::strcmp(name, "vkCreatePipelineCache") == 0) return reinterpret_cast<PFN_vkVoidFunction>(Create);
    if (std::strcmp(name, "vkDestroyPipelineCache") == 0) return reinterpret_cast<PFN_vkVoidFunction>(Destroy);
    if (std::strcmp(name, "vkGetPipelineCacheData") == 0) return reinterpret_cast<PFN_vkVoidFunction>(Data);
    if (std::strcmp(name, "vkMergePipelineCaches") == 0) return reinterpret_cast<PFN_vkVoidFunction>(Merge);
    return nullptr;
}

std::vector<char> Read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    Check(static_cast<bool>(file), "saved cache file is missing");
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void Grow(VkPipelineCache cache, std::size_t bytes = 128) {
    std::lock_guard lock(mutex);
    caches.at(cache).resize(bytes, std::byte{9});
}

void Mark(VkPipelineCache cache, std::size_t index, std::byte value) {
    std::lock_guard lock(mutex);
    caches.at(cache).at(index) = value;
}


}

int main(int argc, char** argv) {
    Check(argc == 2, "expected startup, now, busy, destructor, worker, interval-on, interval-off, read-retry, first-save, external-merge, mapped, mapped-low-memory, mapped-default, mapped-no-slot, mapped-no-protection, mapped-no-helper, mapped-working-set, mapped-stress, mapped-starved, put-off or setting");
    const std::string_view mode(argv[1]);
    Check(mode == "startup" || mode == "now" || mode == "busy" || mode == "destructor" || mode == "worker" || mode == "interval-on" || mode == "interval-off" || mode == "read-retry" || mode == "first-save" || mode == "external-merge" || mode == "mapped" || mode == "mapped-low-memory" || mode == "mapped-default" || mode == "mapped-no-slot" || mode == "mapped-no-protection" || mode == "mapped-no-helper" || mode == "mapped-working-set" || mode == "mapped-stress" || mode == "mapped-starved" || mode == "put-off" || mode == "setting", "unknown mode");
    if (mode == "put-off") {
        const std::uint64_t mib = std::uint64_t{1} << 20u;
        const auto limit = PipelineCache::PutOffsBeforeForcedSave;
        Check(PipelineCache::AffordsSave(4096 * mib, 256 * mib, 2048 * mib, 0) && PipelineCache::AffordsSave(2304 * mib, 256 * mib, 2048 * mib, 0), "a save that leaves the reserve free was put off");
        Check(PipelineCache::AffordsSave(100 * mib, 256 * mib, 0, 0) && PipelineCache::AffordsSave(0, 256 * mib, 2048 * mib, 0), "a save was put off with no reserve or no memory report");
        for (std::uint64_t putOff = 0; putOff < limit; ++putOff) Check(!PipelineCache::AffordsSave(1500 * mib, 256 * mib, 2048 * mib, putOff), "a save under the reserve was written before enough saves in a row were put off");
        Check(PipelineCache::AffordsSave(1500 * mib, 256 * mib, 2048 * mib, limit) && PipelineCache::AffordsSave(256 * mib, 256 * mib, 2048 * mib, limit + 3), "a save the free memory covers was still put off after enough saves in a row were");
        Check(!PipelineCache::AffordsSave(255 * mib, 256 * mib, 2048 * mib, limit) && !PipelineCache::AffordsSave(100 * mib, 256 * mib, 2048 * mib, 1000), "a save the free memory does not cover was written");
        std::puts("put-off: a save under the reserve is written after enough saves in a row were put off, and only when the free memory covers it");
        return 0;
    }
    if (mode == "setting") {
        using Value = std::optional<std::uint64_t>;
        Check(PipelineCache::ParseSetting("256", 20) == Value(std::uint64_t{256} << 20u) && PipelineCache::ParseSetting("0", 10) == Value(0), "a whole number was not read as a setting");
        for (const std::string_view text : {"", " 12", "12 ", "12x", "x12", "-1", "+1", "0x10", "1.5", "off", "18446744073709551616"}) Check(!PipelineCache::ParseSetting(text, 0).has_value(), "a setting that is not a whole number in range was accepted");
        Check(PipelineCache::ParseSetting("18446744073709551615", 0) == Value(std::numeric_limits<std::uint64_t>::max()), "the largest value was not read");
        Check(PipelineCache::ParseSetting("17592186044415", 20) == Value(std::uint64_t{17592186044415u} << 20u), "the largest size in MiB was not read");
        Check(!PipelineCache::ParseSetting("17592186044416", 20).has_value() && !PipelineCache::ParseSetting("18014398509481984", 10).has_value(), "a size that overflows when scaled was accepted");
        std::puts("setting: whole numbers in range are read; text, signs, spaces and sizes that overflow when scaled are refused");
        return 0;
    }
    if (mode == "read-retry" || mode.starts_with("mapped")) return 77;
    const auto root = std::filesystem::temp_directory_path() / ("aps5-cache-allocation-" + std::to_string(std::random_device{}()));
    Check(std::filesystem::create_directory(root), "test cache directory already exists");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{root};
    setenv("ANYPS5_NO_SHADER_CACHE", "0", 1);
    setenv("ANYPS5_SHADER_CACHE_DIR", root.string().c_str(), 1);
    Context context{};
    context.device = reinterpret_cast<VkDevice>(std::uintptr_t{1});
    context.deviceProc = Resolve;
    VkPhysicalDeviceProperties properties{};
    properties.vendorID = 13;
    properties.deviceID = 42;
    if (mode == "startup") {
        failStartup = true;
        bool failed = false;
        try {
            PipelineCache attempt(context, properties);
        } catch (const std::bad_alloc&) {
            failed = true;
        }
        Check(failed && faults == 1, "saver startup allocation failure was not propagated");
        Check(caches.empty(), "failed saver startup leaked the Vulkan pipeline cache");
        {
            PipelineCache retry(context, properties);
            Check(retry.Handle() != VK_NULL_HANDLE, "cache creation could not retry after failed saver startup");
        }
        Check(caches.empty(), "successful retry leaked a Vulkan pipeline cache");
        std::puts("startup: propagated the allocation failure, released the cache and allowed recreation");
        return 0;
    }
    if (mode == "read-retry") initialBytes = 32768;
    if (mode == "interval-on" || mode == "interval-off") {
        const bool intervalOn = mode == "interval-on";
        Check(PipelineCacheTestAccess::SaveInterval() == (intervalOn ? 1s : 0s), "the saver did not select the configured interval");
        {
            PipelineCache cache(context, properties);
            if (intervalOn) {
                const auto deadline = std::chrono::steady_clock::now() + 5s;
                while (!PipelineCacheTestAccess::HasHeader(cache) && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(20ms);
                Check(PipelineCacheTestAccess::HasHeader(cache), "the cache did not save at the shorter interval");
            } else {
                Check(!PipelineCacheTestAccess::HasHeader(cache), "the cache saved with the periodic timer disabled");
            }
        }
        Check(caches.empty(), "the interval test leaked Vulkan objects");
        PipelineCache reloaded(context, properties);
        Check(PipelineCacheTestAccess::HasHeader(reloaded), "device teardown did not save the cache");
        return 0;
    }
    auto cache = std::make_unique<PipelineCache>(context, properties);
    cache->SaveNow();
    std::filesystem::path file;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) if (entry.path().extension() == ".bin") file = entry.path();
    Check(!file.empty(), "initial save created no cache file");
    if (mode == "first-save") {
        Grow(cache->Handle());
        const auto before = creations.load();
        cache->SaveNow();
        Check(Read(file).size() == 24 + 128, "the save after the first one did not write the grown cache");
        Check(creations == before, "a cache read back and merged the file its own first save wrote");
        cache.reset();
        Check(caches.empty(), "the first-save test leaked Vulkan objects");
        std::puts("first-save: the save after a cache's first one in a new folder wrote the file without reading it back");
        return 0;
    }
    if (mode == "external-merge") {
        {
            PipelineCache writer(context, properties);
            Grow(writer.Handle(), 96);
            Mark(writer.Handle(), 40, std::byte{0xb1});
            writer.SaveNow();
        }
        const auto external = Read(file);
        Check(external.size() == 24 + 96 && external[24 + 40] == static_cast<char>(0xb1), "the second writer did not update the cache file");
        Mark(cache->Handle(), 48, std::byte{0xa1});
        auto before = creations.load();
        cache->SaveNow();
        Check(creations == before + 1 && Read(file) == external, "a smaller cache did not merge and keep the other writer's file");
        for (const std::size_t bytes : {std::size_t{128}, std::size_t{160}}) {
            Grow(cache->Handle(), bytes);
            before = creations.load();
            cache->SaveNow();
            const auto saved = Read(file);
            Check(saved.size() == 24 + bytes, "the save after an external merge did not write the grown cache");
            Check(saved[24 + 40] == static_cast<char>(0xb1), "a save after an external merge lost the other writer's entry");
            Check(saved[24 + 48] == static_cast<char>(0xa1), "a save after an external merge lost the cache's own entry");
            Check(creations == before + 1, "a cache that lacks another writer's entries saved over the file without merging it");
        }
        cache.reset();
        Check(caches.empty(), "the external-merge test leaked Vulkan objects");
        std::puts("external-merge: a cache kept merging the file after another writer changed it, also after settling without a write");
        return 0;
    }
    {
        PipelineCache writer(context, properties);
        Grow(writer.Handle(), 96);
        writer.SaveNow();
    }
    const auto original = Read(file);
    Check(original.size() == 24 + 96, "the second writer did not update the cache file");
    Grow(cache->Handle());
    const auto created = creations.load();
    queries = 0;
    armed = true;
    if (mode == "destructor") cache.reset();
    else if (mode == "worker") {
        {
            auto use = cache->Synchronization().LockForPipelineUse();
            std::thread busy([&] { cache->SaveUnlessBusy(); });
            busy.join();
            Check(faults == 0, "a busy save reached the allocation failure before retrying");
        }
        std::unique_lock lock(mutex);
        Check(changed.wait_for(lock, 5s, [] { return faults == 1 && caches.size() == 1; }), "background retry did not encounter the allocation failure and release its temporary cache");
    } else if (mode == "busy") cache->SaveUnlessBusy();
    else cache->SaveNow();
    Check(faults == 1 && !armed, "the snapshot allocation was not exercised");
    Check(creations == created + 1, "the failed snapshot did not merge the other writer's file");
    Check(Read(file) == original, "a failed snapshot replaced the previous cache file");
    {
        std::unique_lock lock(mutex);
        Check(caches.size() == (cache ? 1u : 0u), "failed snapshot leaked its temporary merged cache");
    }
    if (!cache) {
        cache = std::make_unique<PipelineCache>(context, properties);
        Grow(cache->Handle());
    }
    cache->SaveNow();
    Check(Read(file).size() == 24 + 128 && Read(file) != original, "a failed snapshot prevented a later successful save");
    cache.reset();
    Check(caches.empty(), "pipeline cache allocation test leaked Vulkan objects");
    std::printf("%.*s: allocation failure kept the old file, released temporary caches and allowed a retry\n", static_cast<int>(mode.size()), mode.data());
}
