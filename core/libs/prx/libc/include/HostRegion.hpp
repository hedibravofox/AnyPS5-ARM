#ifndef PRX_LIBC_INCLUDE_HOSTREGION_HPP
#define PRX_LIBC_INCLUDE_HOSTREGION_HPP

#ifdef __APPLE__

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/mman.h>

namespace HostRegion {

struct Region {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    vm_prot_t protection = VM_PROT_NONE;
    vm_prot_t maximumProtection = VM_PROT_NONE;
    bool nested = false;
};

inline kern_return_t Query(std::uintptr_t address, Region& region) {
    constexpr natural_t deepest = 1024;
    mach_vm_address_t begin = address;
    mach_vm_size_t bytes = 0;
    natural_t depth = deepest;
    vm_region_submap_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
    const kern_return_t result = mach_vm_region_recurse(mach_task_self(), &begin, &bytes, &depth, reinterpret_cast<vm_region_recurse_info_t>(&info), &count);
    if (result != KERN_SUCCESS) return result;
    region = {static_cast<std::uintptr_t>(begin), static_cast<std::uintptr_t>(begin + bytes), info.protection, info.max_protection, depth != 0};
    return KERN_SUCCESS;
}

inline bool EmptySharedRange(std::uintptr_t address, std::size_t bytes) {
    for (auto cursor = address; cursor < address + bytes;) {
        Region region;
        if (Query(cursor, region) != KERN_SUCCESS || region.begin > cursor || region.end <= cursor) return false;
        if (!region.nested || region.maximumProtection != VM_PROT_NONE) return false;
        cursor = region.end;
    }
    return bytes != 0;
}

inline void* MapUnused(std::uintptr_t address, std::size_t bytes, int protection) {
    void* const wanted = reinterpret_cast<void*>(address);
    void* const mapped = mmap(wanted, bytes, protection, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapped == wanted || mapped == MAP_FAILED) return mapped;
    munmap(mapped, bytes);
    if (EmptySharedRange(address, bytes)) return mmap(wanted, bytes, protection, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
    errno = EEXIST;
    return MAP_FAILED;
}

}

#endif

#endif
