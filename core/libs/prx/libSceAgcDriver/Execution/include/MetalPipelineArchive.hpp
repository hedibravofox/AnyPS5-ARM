#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALPIPELINEARCHIVE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALPIPELINEARCHIVE_HPP

#import <Metal/Metal.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <vector>

namespace AgcDriver::Metal {

constexpr std::size_t PipelineArchiveSegments = 32;

struct PipelineArchiveSave {
    std::uint64_t startUs = 0;
    std::uint64_t durationUs = 0;
    std::uint64_t pipelines = 0;
    std::uint64_t bytes = 0;
    std::uint64_t thread = 0;
    bool written = false;
    std::string error;
};

struct PipelineArchive {
    PipelineArchive() = default;
    PipelineArchive(const PipelineArchive&) = delete;
    PipelineArchive& operator=(const PipelineArchive&) = delete;
    ~PipelineArchive();
    NSArray<id<MTLBinaryArchive>>* lookup = nil;
    id<MTLBinaryArchive> own = nil;
    std::filesystem::path ownPath;
    std::vector<std::filesystem::path> loaded;
    std::shared_mutex use;
    std::mutex mutex;
    std::uint64_t unsaved = 0;
    std::chrono::steady_clock::time_point saved = std::chrono::steady_clock::now();
    std::chrono::steady_clock::duration interval = std::chrono::seconds(30);
    std::mutex recorded;
    bool counted = false;
    std::vector<std::filesystem::path> archivers;
    std::uint64_t saves = 0;
    PipelineArchiveSave lastSave;
};

class TurnMutex {
public:
    void lock();
    void unlock();

private:
    std::mutex mutex;
    std::condition_variable changed;
    std::uint64_t next = 0;
    std::uint64_t serving = 0;
};

class GpuArchiverShare {
public:
    GpuArchiverShare();
    GpuArchiverShare(const GpuArchiverShare&) = delete;
    GpuArchiverShare& operator=(const GpuArchiverShare&) = delete;

private:
    std::shared_lock<std::shared_mutex> shared;
};

class GpuArchiverClaim {
public:
    GpuArchiverClaim();
    GpuArchiverClaim(const GpuArchiverClaim&) = delete;
    GpuArchiverClaim& operator=(const GpuArchiverClaim&) = delete;
    ~GpuArchiverClaim();
    std::vector<std::filesystem::path> Take();

private:
    std::unique_lock<TurnMutex> turn;
    std::unique_lock<std::shared_mutex> exclusive;
    std::filesystem::path directory;
    std::set<std::string> before;
    int descriptor = -1;
};

std::string OperatingSystemBuild();
std::string FileNameOf(NSString* name);
std::filesystem::path GpuArchiverDirectory();
std::vector<std::filesystem::path> RecordedArchiverFolders(PipelineArchive& owner);
void ReleaseGpuArchiverFolders(const std::vector<std::filesystem::path>& folders);
std::filesystem::path PipelineArchiveDirectory(id<MTLDevice> device);
void OpenPipelineArchive(PipelineArchive& owner, id<MTLDevice> device, const std::filesystem::path& directory);
bool SavePipelineArchive(PipelineArchive& owner);
id<MTLRenderPipelineState> ArchivedRenderPipeline(PipelineArchive& owner, id<MTLDevice> device, MTLRenderPipelineDescriptor* descriptor, MTLPipelineOption options, MTLAutoreleasedRenderPipelineReflection* reflection, NSError** error);
id<MTLComputePipelineState> ArchivedComputePipeline(PipelineArchive& owner, id<MTLDevice> device, MTLComputePipelineDescriptor* descriptor, MTLPipelineOption options, MTLAutoreleasedComputePipelineReflection* reflection, NSError** error);

}

#endif
