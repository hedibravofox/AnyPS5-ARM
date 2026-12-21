#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALLIBRARYSTORE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALLIBRARYSTORE_HPP

#import <Metal/Metal.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace AgcDriver::Metal {

struct LibraryStoreCounts {
    std::uint64_t loaded = 0;
    std::uint64_t compiled = 0;
    std::uint64_t stored = 0;
    std::uint64_t failed = 0;
    std::uint64_t dropped = 0;
};

struct LibraryStore {
    std::filesystem::path directory;
    std::mutex mutex;
    std::unordered_map<std::string, std::pair<id<MTLLibrary>, std::string>> libraries;
    std::unordered_map<const void*, std::pair<id<MTLFunction>, std::string>> pending;
    std::unordered_set<std::string> harvested;
    dispatch_queue_t queue = nil;
    dispatch_group_t group = nil;
    std::atomic<bool> closing{false};
    std::atomic<std::uint64_t> loaded{0};
    std::atomic<std::uint64_t> compiled{0};
    std::atomic<std::uint64_t> stored{0};
    std::atomic<std::uint64_t> failed{0};
    std::atomic<std::uint64_t> dropped{0};
};

std::filesystem::path LibraryStoreDirectory(id<MTLDevice> device);
void OpenLibraryStore(LibraryStore& store, const std::filesystem::path& directory);
void WaitForHarvests(LibraryStore& store);
LibraryStoreCounts CloseLibraryStore(LibraryStore& store);
std::string LibraryStoreKey(const std::string& source, MTLCompileOptions* options);
id<MTLFunction> StoredFunction(LibraryStore& store, id<MTLDevice> device, const std::string& key);
void NoteCompiledFunction(LibraryStore& store, id<MTLFunction> function, const std::string& key);
void HarvestLibraries(LibraryStore& store, id<MTLDevice> device, MTLComputePipelineDescriptor* descriptor);
void HarvestLibraries(LibraryStore& store, id<MTLDevice> device, MTLRenderPipelineDescriptor* descriptor);
std::vector<std::uint8_t> ArchiveLibrarySlice(std::span<const std::uint8_t> archive);

}

#endif
