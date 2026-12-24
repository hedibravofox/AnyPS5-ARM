#include "prx/libkernel/include/Api.hpp"
#include <cerrno>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/DirectMemory/DirectMemory.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include "prx/libkernel/Module/EhFrame.hpp"
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
#include "prx/libc/include/specifics/linux/ElfTypes.hpp"
#include <mutex>
#include <unistd.h>
#include <unordered_map>

extern "C" std::int32_t ModuleIdForImage_nid_no_patch(const void* native);

namespace {

constexpr char Caller[] = "sceKernelGetModuleInfoFromAddr";
constexpr char GuestModuleSuffix[] = ".guest.prx";
constexpr std::uint64_t TerminatorSize = 4;
constexpr std::int32_t ProtRead = 1;
constexpr std::int32_t ProtWrite = 2;
constexpr std::int32_t ProtExecute = 4;

template<typename TInfo>
constexpr bool Extended = std::is_same_v<TInfo, ModuleInfoEx>;

std::uint32_t ToU32(std::uint64_t value, const char* field) {
    if (value > std::numeric_limits<std::uint32_t>::max())
        throw std::runtime_error(std::string("module info: ") + field + " exceeds 32 bits");
    return static_cast<std::uint32_t>(value);
}

std::string ModuleName(std::string fileName) {
    if (fileName.size() > sizeof(GuestModuleSuffix) - 1 && fileName.ends_with(GuestModuleSuffix))
        fileName.resize(fileName.size() - (sizeof(GuestModuleSuffix) - 1));
    return fileName;
}

template<typename TInfo>
void SetName(TInfo& info, const std::string& name) {
    if (name.size() >= sizeof(info.name))
        throw std::runtime_error("module info: module name too long: " + name);
    std::memcpy(info.name, name.c_str(), name.size() + 1);
}

struct GuestImage {
    const void* native;
    std::uintptr_t address;
};

std::uint64_t PageSpan(std::uint64_t address, std::uint64_t size) {
    constexpr std::uint64_t pageMask = PS5_PAGE_SIZE - 1;
    return ((address + size + pageMask) & ~pageMask) - (address & ~pageMask);
}

struct MachImage {
    const mach_header_64* header;
    std::uintptr_t slide;
    const char* path;
};

std::vector<MachImage> MachImages() {
    std::vector<MachImage> images;
    const auto count = _dyld_image_count();
    for (std::uint32_t index = 0; index < count; ++index) {
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
        if (header == nullptr || header->magic != MH_MAGIC_64) continue;
        const MachImage image{header, static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(index)), _dyld_get_image_name(index)};
        if (header->filetype == MH_EXECUTE) images.insert(images.begin(), image);
        else images.push_back(image);
    }
    return images;
}

template<typename TVisit>
void ForEachSegment(const MachImage& image, TVisit&& visit) {
    const auto* command = reinterpret_cast<const load_command*>(image.header + 1);
    for (std::uint32_t i = 0; i < image.header->ncmds; ++i) {
        if (command->cmd == LC_SEGMENT_64) visit(*reinterpret_cast<const segment_command_64*>(command));
        command = reinterpret_cast<const load_command*>(reinterpret_cast<const std::uint8_t*>(command) + command->cmdsize);
    }
}

bool GuestSegment(const segment_command_64& segment) {
    return std::strncmp(segment.segname, "__ELF", 5) == 0;
}

bool Relinked(const MachImage& image) {
    bool relinked = false;
    ForEachSegment(image, [&](const segment_command_64& segment) { relinked = relinked || GuestSegment(segment); });
    return relinked;
}

bool Reported(const segment_command_64& segment, bool relinked) {
    if (segment.vmsize == 0 || (segment.initprot & (VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE)) == 0) return false;
    return relinked ? GuestSegment(segment) : std::strncmp(segment.segname, SEG_LINKEDIT, sizeof(segment.segname)) != 0;
}

std::int32_t Protection(const segment_command_64& segment) {
    return ((segment.initprot & VM_PROT_READ) ? ProtRead : 0) | ((segment.initprot & VM_PROT_WRITE) ? ProtWrite : 0) |
        ((segment.initprot & VM_PROT_EXECUTE) ? ProtExecute : 0);
}

std::string_view ImagePath(const MachImage& image) {
    return image.path ? image.path : "";
}

std::string ImageName(const MachImage& image) {
    const std::string path(ImagePath(image));
    return ModuleName(path.substr(path.find_last_of('/') + 1));
}

void* ImageHandle(const MachImage& image) {
    void* handle = ::dlopen(image.header->filetype == MH_EXECUTE ? nullptr : image.path, RTLD_LAZY | RTLD_NOLOAD);
    if (!handle) throw std::runtime_error("module info: cannot open a loaded image");
    ::dlclose(handle);
    return handle;
}

const MachImage* ImageContaining(const std::vector<MachImage>& images, std::uintptr_t address) {
    for (const auto& image : images) {
        bool found = false;
        ForEachSegment(image, [&](const segment_command_64& segment) {
            const auto start = image.slide + segment.vmaddr;
            if (segment.vmsize != 0 && std::strncmp(segment.segname, SEG_PAGEZERO, sizeof(segment.segname)) != 0 &&
                address >= start && address - start < segment.vmsize)
                found = true;
        });
        if (found) return &image;
    }
    return nullptr;
}

template<typename TInfo>
bool Fill(std::uintptr_t address, TInfo& info) {
    const auto images = MachImages();
    const auto* image = ImageContaining(images, address);
    if (!image) return false;
    SetName(info, ImageName(*image));
    const bool relinked = Relinked(*image);
    ForEachSegment(*image, [&](const segment_command_64& command) {
        if (!Reported(command, relinked) || info.segment_count >= std::size(info.segments)) return;
        auto& segment = info.segments[info.segment_count++];
        segment.address = image->slide + command.vmaddr;
        segment.size = ToU32(command.vmsize, "segment size");
        segment.prot = Protection(command);
    });
    if constexpr (Extended<TInfo>) {
        info.id = ModuleIdForImage_nid_no_patch(ImageHandle(*image));
        info.ref_count = 1;
        unsigned long size = 0;
        if (const auto* frames = getsectiondata(image->header, SEG_TEXT, "__eh_frame", &size); frames && size != 0) {
            info.eh_frame_addr = reinterpret_cast<std::uintptr_t>(frames);
            info.eh_frame_size = ToU32(size, "eh_frame size");
        }
        if (const auto* meta = getsectiondata(image->header, "__APS5DATA", "__meta", &size); meta && size >= 0x60) {
            std::uint64_t version = 0, loadBias = 0, count = 0;
            std::memcpy(&version, meta, sizeof(version));
            std::memcpy(&loadBias, meta + 0x08, sizeof(loadBias));
            std::memcpy(&count, meta + 0x58, sizeof(count));
            if (version == 2 && count <= (size - 0x60) / sizeof(Elf64_Phdr)) {
                for (std::uint64_t index = 0; index < count; ++index) {
                    Elf64_Phdr header;
                    std::memcpy(&header, meta + 0x60 + index * sizeof(header), sizeof(header));
                    if (header.p_type != PT_GNU_EH_FRAME) continue;
                    info.eh_frame_hdr_addr = loadBias + header.p_vaddr;
                    info.eh_frame_hdr_size = ToU32(header.p_memsz, "eh_frame_hdr size");
                    break;
                }
            }
        }
    }
    return true;
}

std::vector<GuestImage> GuestImages() {
    std::vector<GuestImage> images;
    for (const auto& image : MachImages()) {
        if (image.header->filetype != MH_EXECUTE && !ImagePath(image).ends_with(".prx")) continue;
        images.push_back({ImageHandle(image), reinterpret_cast<std::uintptr_t>(image.header)});
    }
    return images;
}

std::uint64_t GuestSegmentBytes() {
    constexpr auto allAccess = VM_PROT_READ | VM_PROT_WRITE | VM_PROT_EXECUTE;
    std::uint64_t bytes = 0;
    for (const auto& image : MachImages()) {
        if (image.header->filetype != MH_EXECUTE && !ImagePath(image).ends_with(GuestModuleSuffix)) continue;
        const bool relinked = Relinked(image);
        ForEachSegment(image, [&](const segment_command_64& segment) {
            const bool header = std::strncmp(segment.segname, SEG_TEXT, sizeof(segment.segname)) == 0;
            if (Reported(segment, relinked) && (relinked || !header) && (segment.initprot & allAccess) != allAccess)
                bytes += PageSpan(segment.vmaddr, segment.vmsize);
        });
    }
    return bytes;
}

bool SystemImage(const GuestImage& image) {
    const auto* header = reinterpret_cast<const mach_header_64*>(image.address);
    if (header->filetype == MH_EXECUTE) return false;
    Dl_info symbol{};
    if (!::dladdr(header, &symbol) || symbol.dli_fname == nullptr) return true;
    return !std::string_view(symbol.dli_fname).ends_with(GuestModuleSuffix);
}

template<typename TInfo>
int FillModuleInfo(KernelModule handle, TInfo* info, bool titleOnly) {
    if (!info) return SCE_KERNEL_ERROR_EFAULT;
    std::uint64_t size = 0;
    if (!GuestCopyIn_nid_no_patch(&size, &info->st_size, sizeof(size))) return SCE_KERNEL_ERROR_EFAULT;
    if (size != sizeof(TInfo)) return SCE_KERNEL_ERROR_EINVAL;
    for (const auto& image : GuestImages()) {
        if (ModuleIdForImage_nid_no_patch(image.native) != handle) continue;
        if (titleOnly && SystemImage(image)) return SCE_KERNEL_ERROR_EPERM;
        TInfo result{};
        result.st_size = sizeof(TInfo);
        if (!Fill(image.address, result)) return SCE_KERNEL_ERROR_ESRCH;
        if (!GuestCopyOut_nid_no_patch(info, &result, sizeof(result))) return SCE_KERNEL_ERROR_EFAULT;
        return 0;
    }
    return SCE_KERNEL_ERROR_ESRCH;
}

int FillModuleList(KernelModule* handles, std::size_t count, std::size_t* actual, bool titleOnly) {
    if (!handles) return SCE_KERNEL_ERROR_EFAULT;
    auto images = GuestImages();
    if (titleOnly) std::erase_if(images, SystemImage);
    std::vector<KernelModule> localHandles;
    const std::size_t copyCount = std::min(images.size(), count);
    localHandles.reserve(copyCount);
    for (std::size_t i = 0; i < copyCount; ++i) localHandles.push_back(ModuleIdForImage_nid_no_patch(images[i].native));
    if (copyCount > 0 && !GuestCopyOut_nid_no_patch(handles, localHandles.data(), copyCount * sizeof(KernelModule))) return SCE_KERNEL_ERROR_EFAULT;
    if (images.size() > count) return SCE_KERNEL_ERROR_ENOMEM;
    if (!actual) return SCE_KERNEL_ERROR_EFAULT;
    const std::size_t actualSize = images.size();
    if (!GuestCopyOut_nid_no_patch(actual, &actualSize, sizeof(actualSize))) return SCE_KERNEL_ERROR_EFAULT;
    return 0;
}

}

extern "C" {

int APS5_VABI sceKernelGetModuleInfoFromAddr(std::uint64_t address, int flags, ModuleInfoEx* info) {
    if (flags != 1 && flags != 2) {
        if (!info) throw std::invalid_argument("sceKernelGetModuleInfoFromAddr: null info with flags " + std::to_string(flags));
        ModuleInfoEx empty{};
        if (!GuestCopyOut_nid_no_patch(info, &empty, sizeof(empty))) return SCE_KERNEL_ERROR_EFAULT;
        return SCE_KERNEL_ERROR_EINVAL;
    }
    if (!info) return SCE_KERNEL_ERROR_EFAULT;
    ModuleInfoEx result{};
    Dl_info symbol{};
    const bool found = Fill(static_cast<std::uintptr_t>(address), result) &&
        ::dladdr(reinterpret_cast<const void*>(address), &symbol) != 0 && symbol.dli_fbase != nullptr;
    const GuestImage image{nullptr, found ? reinterpret_cast<std::uintptr_t>(symbol.dli_fbase) : 0};
    if (!found || (flags == 2 && SystemImage(image))) {
        ModuleInfoEx empty{};
        if (!GuestCopyOut_nid_no_patch(info, &empty, sizeof(empty))) return SCE_KERNEL_ERROR_EFAULT;
        return SCE_KERNEL_ERROR_ESRCH;
    }
    if (!GuestCopyOut_nid_no_patch(info, &result, sizeof(result))) return SCE_KERNEL_ERROR_EFAULT;
    return 0;
}

int APS5_VABI sceKernelGetModuleList(KernelModule* handles, std::size_t count, std::size_t* actual) {
    return FillModuleList(handles, count, actual, false);
}

int APS5_VABI sceKernelGetModuleList2(KernelModule* handles, std::size_t count, std::size_t* actual) {
    return FillModuleList(handles, count, actual, true);
}

int APS5_VABI sceKernelGetModuleInfo(KernelModule handle, ModuleInfo* info) {
    return FillModuleInfo(handle, info, false);
}

int APS5_VABI sceKernelGetModuleInfo2(KernelModule handle, ModuleInfo* info) {
    return FillModuleInfo(handle, info, true);
}

KernelModule APS5_VABI sceKernelGetExecutableModuleHandle() {
    const auto images = GuestImages();
    if (images.empty()) throw std::runtime_error("sceKernelGetExecutableModuleHandle: the main program is not loaded");
    return ModuleIdForImage_nid_no_patch(images.front().native);
}

int GetModuleInfoExByHandle_nid_no_patch(KernelModule handle, ModuleInfoEx* info) {
    return FillModuleInfo(handle, info, false);
}

std::int32_t APS5_VABI sceKernelGetLibkernelTextLocation_nid_postfix(void** address, std::size_t* size) {
    if (!address || !size) throw std::invalid_argument("sceKernelGetLibkernelTextLocation: null argument");
    const auto images = GuestImages();
    if (images.empty()) throw std::runtime_error("sceKernelGetLibkernelTextLocation: the main program is not loaded");
    ModuleInfo info{};
    const bool found = Fill(images.front().address, info);
    if (!found || info.segment_count == 0)
        throw std::runtime_error("sceKernelGetLibkernelTextLocation: the main program has no segments");
    void* localAddress = reinterpret_cast<void*>(static_cast<std::uintptr_t>(info.segments[0].address));
    std::size_t localSize = info.segments[0].size;
    const int savedErrno = errno;
    if (!GuestCopyOut_nid_no_patch(address, &localAddress, sizeof(localAddress)) ||
        !GuestCopyOut_nid_no_patch(size, &localSize, sizeof(localSize))) {
        errno = savedErrno;
        throw std::invalid_argument("sceKernelGetLibkernelTextLocation: unmapped argument");
    }
    errno = savedErrno;
    return 0;
}

std::int32_t APS5_VABI sceKernelInternalMemoryGetModuleSegmentInfo_nid_postfix(InternalSegmentInfo* result) {
    if (!result) throw std::invalid_argument("sceKernelInternalMemoryGetModuleSegmentInfo: result is null");
    void* address = nullptr;
    std::size_t size = 0;
    const auto status = sceKernelGetLibkernelTextLocation_nid_postfix(&address, &size);
    if (status != 0) return status;
    const InternalSegmentInfo localResult{reinterpret_cast<std::uintptr_t>(address), size};
    const int savedErrno = errno;
    if (!GuestCopyOut_nid_no_patch(result, &localResult, sizeof(localResult))) {
        errno = savedErrno;
        throw std::invalid_argument("sceKernelInternalMemoryGetModuleSegmentInfo: unmapped result");
    }
    errno = savedErrno;
    return 0;
}

std::uint64_t GuestImageSegmentBytes_nid_no_patch() {
    return GuestSegmentBytes();
}

}
