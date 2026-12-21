#include "prx/libSceAgcDriver/Execution/include/MetalLibraryStore.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalPipelineArchive.hpp"

#include "ShaderCacheDirectory.hpp"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string_view>
#include <iterator>
#include <system_error>

namespace AgcDriver::Metal {

namespace {

constexpr std::uint32_t FileMagic = 0x31534c41u;
constexpr std::uint32_t FileFormat = 1;
constexpr std::uint32_t FatMagic = 0xcbfebabeu;
constexpr std::uint32_t AirCpuType = 0x01000017u;

struct FileHeader {
    std::uint32_t magic = FileMagic;
    std::uint32_t format = FileFormat;
    std::uint32_t nameBytes = 0;
    std::uint32_t dataBytes = 0;
    char key[32] = {};
};

static_assert(sizeof(FileHeader) == 48);

struct Harvest {
    id<MTLFunction> function = nil;
    std::string key;
};

std::uint32_t BigEndian(const std::uint8_t* bytes) {
    return (static_cast<std::uint32_t>(bytes[0]) << 24u) | (static_cast<std::uint32_t>(bytes[1]) << 16u) | (static_cast<std::uint32_t>(bytes[2]) << 8u) | bytes[3];
}

std::filesystem::path FileOf(const LibraryStore& store, const std::string& key) {
    return store.directory / key.substr(0, 2) / (key + ".library");
}

void Report(const char* what, const std::string& detail) {
    static std::atomic<int> reported{0};
    if (reported.fetch_add(1) < 4) std::fprintf(stderr, "[metal-library-store] %s: %s\n", what, detail.c_str());
}

std::filesystem::path ArchiverDirectory() {
    char cache[1024] = {};
    if (confstr(_CS_DARWIN_USER_CACHE_DIR, cache, sizeof(cache)) == 0 || cache[0] == '\0') return {};
    NSString* bundle = NSBundle.mainBundle.bundleIdentifier;
    if (bundle.length != 0) return std::filesystem::path(cache) / bundle.UTF8String / "com.apple.gpuarchiver";
    return std::filesystem::path(cache) / "com.apple.gpuarchiver";
}

std::set<std::string> ArchiverFolders(const std::filesystem::path& directory) {
    std::set<std::string> folders;
    if (directory.empty()) return folders;
    std::error_code failed;
    for (std::filesystem::directory_iterator it(directory, failed), end; !failed && it != end; it.increment(failed)) {
        const auto name = it->path().filename().string();
        if (name.starts_with("gpuarchiver-")) folders.insert(name);
    }
    return folders;
}

std::vector<Harvest> TakePending(LibraryStore& store, std::initializer_list<id<MTLFunction>> functions) {
    std::vector<Harvest> taken;
    std::lock_guard lock(store.mutex);
    for (id<MTLFunction> function : functions) {
        if (function == nil) continue;
        const auto found = store.pending.find((__bridge const void*)function);
        if (found == store.pending.end()) continue;
        if (store.harvested.insert(found->second.second).second) taken.push_back({found->second.first, found->second.second});
        store.pending.erase(found);
    }
    return taken;
}

bool WriteLibrary(const LibraryStore& store, const std::string& key, const std::string& name, const std::vector<std::uint8_t>& data) {
    FileHeader header;
    header.nameBytes = static_cast<std::uint32_t>(name.size());
    header.dataBytes = static_cast<std::uint32_t>(data.size());
    std::memcpy(header.key, key.data(), std::min(key.size(), sizeof(header.key)));
    std::vector<std::byte> bytes(sizeof(header) + name.size() + data.size());
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), name.data(), name.size());
    std::memcpy(bytes.data() + sizeof(header) + name.size(), data.data(), data.size());
    return ShaderRecompiler::WriteFileAtomically(FileOf(store, key), bytes);
}

template <typename TAdd>
void HarvestOne(LibraryStore& store, id<MTLDevice> device, const std::vector<Harvest>& harvests, TAdd&& add) {
    if (store.closing) {
        store.dropped += harvests.size();
        return;
    }
    const auto archiver = ArchiverDirectory();
    static std::atomic<unsigned> serial{0};
    const auto temporary = store.directory / (".harvest-" + std::to_string(getpid()) + "-" + std::to_string(serial.fetch_add(1)));
    std::vector<std::uint8_t> archive;
    const auto before = ArchiverFolders(archiver);
    @autoreleasepool {
        NSError* error = nil;
        id<MTLBinaryArchive> made = [device newBinaryArchiveWithDescriptor:[MTLBinaryArchiveDescriptor new] error:&error];
        if (made == nil) {
            store.failed += harvests.size();
            Report("cannot make an archive", error != nil ? error.localizedDescription.UTF8String : "unknown error");
            return;
        }
        const bool added = add(made, &error);
        std::error_code failed;
        std::filesystem::create_directories(store.directory, failed);
        if (added && [made serializeToURL:[NSURL fileURLWithPath:[NSString stringWithUTF8String:temporary.c_str()]] error:&error]) {
            std::vector<std::byte> bytes;
            if (ShaderRecompiler::ReadWholeFile(temporary, bytes)) archive.assign(reinterpret_cast<const std::uint8_t*>(bytes.data()), reinterpret_cast<const std::uint8_t*>(bytes.data()) + bytes.size());
        } else {
            Report(added ? "cannot write an archive" : "cannot add a pipeline", error != nil ? error.localizedDescription.UTF8String : "unknown error");
        }
        std::filesystem::remove(temporary, failed);
    }
    const auto after = ArchiverFolders(archiver);
    std::set<std::string> created;
    std::set_difference(after.begin(), after.end(), before.begin(), before.end(), std::inserter(created, created.end()));
    if (created.size() == 1u && !archive.empty()) {
        std::error_code failed;
        std::filesystem::remove_all(archiver / *created.begin(), failed);
    }
    const auto slice = ArchiveLibrarySlice(archive);
    id<MTLLibrary> library = nil;
    if (!slice.empty()) {
        NSError* error = nil;
        library = [device newLibraryWithData:dispatch_data_create(slice.data(), slice.size(), nil, DISPATCH_DATA_DESTRUCTOR_DEFAULT) error:&error];
        if (library == nil) Report("cannot read an archive's library", error != nil ? error.localizedDescription.UTF8String : "unknown error");
    }
    for (const auto& harvest : harvests) {
        std::string name;
        std::size_t matches = 0;
        for (NSString* candidate in library.functionNames) {
            id<MTLFunction> function = [library newFunctionWithName:candidate];
            if (function != nil && function.functionType == harvest.function.functionType) {
                name = candidate.UTF8String;
                ++matches;
            }
        }
        if (matches == 1 && WriteLibrary(store, harvest.key, name, slice)) ++store.stored;
        else ++store.failed;
    }
}

}

std::filesystem::path LibraryStoreDirectory(id<MTLDevice> device) {
    if (std::getenv("APS5_NO_LIBRARY_STORE") != nullptr) return {};
    const auto root = ShaderRecompiler::ShaderCacheDirectory();
    const auto build = OperatingSystemBuild();
    if (root.empty() || build.empty()) return {};
    return root / "metallib" / build / FileNameOf(device.name) / ("format-" + std::to_string(FileFormat));
}

void OpenLibraryStore(LibraryStore& store, const std::filesystem::path& directory) {
    store.directory = directory;
    if (directory.empty()) return;
    store.queue = dispatch_queue_create("AnyPS5 Metal library store", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_UTILITY, 0));
    store.group = dispatch_group_create();
}

void WaitForHarvests(LibraryStore& store) {
    if (store.group != nil) dispatch_group_wait(store.group, DISPATCH_TIME_FOREVER);
}

LibraryStoreCounts CloseLibraryStore(LibraryStore& store) {
    store.closing = true;
    WaitForHarvests(store);
    LibraryStoreCounts counts{store.loaded.load(), store.compiled.load(), store.stored.load(), store.failed.load(), store.dropped.load()};
    if (counts.loaded + counts.compiled + counts.failed != 0) std::fprintf(stderr, "[metal-library-store] loaded %llu, compiled %llu, stored %llu, failed %llu, left for a later start %llu\n", static_cast<unsigned long long>(counts.loaded), static_cast<unsigned long long>(counts.compiled), static_cast<unsigned long long>(counts.stored), static_cast<unsigned long long>(counts.failed), static_cast<unsigned long long>(counts.dropped));
    return counts;
}

std::string LibraryStoreKey(const std::string& source, MTLCompileOptions* options) {
    std::string keyed = "format " + std::to_string(FileFormat) + " language " + std::to_string(static_cast<unsigned long long>(options.languageVersion)) + " math " + std::to_string(static_cast<long long>(options.mathMode)) + " functions " + std::to_string(static_cast<long long>(options.mathFloatingPointFunctions)) + "\n";
    keyed += source;
    const auto hash = ShaderRecompiler::HashBytes<2>(std::as_bytes(std::span(keyed.data(), keyed.size())), {0x4c494252ull, 0x53544f52ull});
    char text[33];
    std::snprintf(text, sizeof(text), "%016llx%016llx", static_cast<unsigned long long>(hash[0]), static_cast<unsigned long long>(hash[1]));
    return text;
}

id<MTLFunction> StoredFunction(LibraryStore& store, id<MTLDevice> device, const std::string& key) {
    if (store.directory.empty()) return nil;
    id<MTLLibrary> library = nil;
    std::string name;
    {
        std::lock_guard lock(store.mutex);
        if (const auto found = store.libraries.find(key); found != store.libraries.end()) {
            library = found->second.first;
            name = found->second.second;
        }
    }
    if (library == nil) {
        std::vector<std::byte> bytes;
        if (!ShaderRecompiler::ReadWholeFile(FileOf(store, key), bytes)) return nil;
        FileHeader header;
        if (bytes.size() < sizeof(header)) {
            ++store.failed;
            return nil;
        }
        std::memcpy(&header, bytes.data(), sizeof(header));
        if (header.magic != FileMagic || header.format != FileFormat || std::string_view(header.key, sizeof(header.key)) != key || bytes.size() != sizeof(header) + static_cast<std::size_t>(header.nameBytes) + header.dataBytes) {
            ++store.failed;
            Report("malformed file", FileOf(store, key).string());
            return nil;
        }
        name.assign(reinterpret_cast<const char*>(bytes.data() + sizeof(header)), header.nameBytes);
        const auto* data = bytes.data() + sizeof(header) + header.nameBytes;
        NSError* error = nil;
        library = [device newLibraryWithData:dispatch_data_create(data, header.dataBytes, nil, DISPATCH_DATA_DESTRUCTOR_DEFAULT) error:&error];
        if (library == nil) {
            ++store.failed;
            Report("cannot load", FileOf(store, key).string() + ": " + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
            return nil;
        }
        std::lock_guard lock(store.mutex);
        store.libraries.emplace(key, std::make_pair(library, name));
    }
    NSError* error = nil;
    id<MTLFunction> function = [library newFunctionWithName:[NSString stringWithUTF8String:name.c_str()] constantValues:[MTLFunctionConstantValues new] error:&error];
    if (function == nil) {
        ++store.failed;
        Report("a stored library lacks its function", FileOf(store, key).string());
        return nil;
    }
    ++store.loaded;
    return function;
}

void NoteCompiledFunction(LibraryStore& store, id<MTLFunction> function, const std::string& key) {
    if (store.directory.empty() || function == nil) return;
    ++store.compiled;
    std::lock_guard lock(store.mutex);
    if (!store.harvested.contains(key)) store.pending[(__bridge const void*)function] = {function, key};
}

void HarvestLibraries(LibraryStore& store, id<MTLDevice> device, MTLComputePipelineDescriptor* descriptor) {
    if (store.directory.empty()) return;
    auto harvests = TakePending(store, {descriptor.computeFunction});
    if (harvests.empty()) return;
    MTLComputePipelineDescriptor* copied = [descriptor copy];
    copied.binaryArchives = nil;
    LibraryStore* owner = &store;
    dispatch_group_async(store.group, store.queue, ^{
        HarvestOne(*owner, device, harvests, [&](id<MTLBinaryArchive> archive, NSError** error) { return static_cast<bool>([archive addComputePipelineFunctionsWithDescriptor:copied error:error]); });
    });
}

void HarvestLibraries(LibraryStore& store, id<MTLDevice> device, MTLRenderPipelineDescriptor* descriptor) {
    if (store.directory.empty()) return;
    auto harvests = TakePending(store, {descriptor.vertexFunction, descriptor.fragmentFunction});
    if (harvests.empty()) return;
    MTLRenderPipelineDescriptor* copied = [descriptor copy];
    copied.binaryArchives = nil;
    LibraryStore* owner = &store;
    dispatch_group_async(store.group, store.queue, ^{
        HarvestOne(*owner, device, harvests, [&](id<MTLBinaryArchive> archive, NSError** error) { return static_cast<bool>([archive addRenderPipelineFunctionsWithDescriptor:copied error:error]); });
    });
}

std::vector<std::uint8_t> ArchiveLibrarySlice(std::span<const std::uint8_t> archive) {
    if (archive.size() < 8 || BigEndian(archive.data()) != FatMagic) return {};
    const std::uint64_t slices = BigEndian(archive.data() + 4);
    if (archive.size() < 8 + slices * 20u) return {};
    for (std::uint64_t slice = 0; slice < slices; ++slice) {
        const auto* entry = archive.data() + 8 + slice * 20u;
        const std::uint64_t offset = BigEndian(entry + 8);
        const std::uint64_t size = BigEndian(entry + 12);
        if (BigEndian(entry) == AirCpuType && size != 0 && offset <= archive.size() && size <= archive.size() - offset) return {archive.begin() + static_cast<std::ptrdiff_t>(offset), archive.begin() + static_cast<std::ptrdiff_t>(offset + size)};
    }
    return {};
}

}
