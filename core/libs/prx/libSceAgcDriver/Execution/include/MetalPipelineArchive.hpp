#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALPIPELINEARCHIVE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALPIPELINEARCHIVE_HPP

#import <Metal/Metal.h>

#include <chrono>
#include <cstdint>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <vector>

namespace AgcDriver::Metal {

struct PipelineArchive {
    PipelineArchive() = default;
    PipelineArchive(const PipelineArchive&) = delete;
    PipelineArchive& operator=(const PipelineArchive&) = delete;
    ~PipelineArchive();
    NSArray<id<MTLBinaryArchive>>* lookup = nil;
    id<MTLBinaryArchive> own = nil;
    std::filesystem::path ownPath;
    std::vector<std::filesystem::path> loaded;
    bool compacting = false;
    bool pruned = false;
    std::shared_mutex use;
    std::mutex mutex;
    std::uint64_t unsaved = 0;
    std::chrono::steady_clock::time_point saved = std::chrono::steady_clock::now();
    std::mutex archiverWatch;
    std::atomic<bool> archiverSettled{false};
    std::filesystem::path archiver;
};

std::filesystem::path PipelineArchiveDirectory(id<MTLDevice> device);
void OpenPipelineArchive(PipelineArchive& owner, id<MTLDevice> device, const std::filesystem::path& directory);
bool SavePipelineArchive(PipelineArchive& owner);
id<MTLRenderPipelineState> ArchivedRenderPipeline(PipelineArchive& owner, id<MTLDevice> device, MTLRenderPipelineDescriptor* descriptor, MTLPipelineOption options, MTLAutoreleasedRenderPipelineReflection* reflection, NSError** error);
id<MTLComputePipelineState> ArchivedComputePipeline(PipelineArchive& owner, id<MTLDevice> device, MTLComputePipelineDescriptor* descriptor, MTLPipelineOption options, MTLAutoreleasedComputePipelineReflection* reflection, NSError** error);

}

#endif
