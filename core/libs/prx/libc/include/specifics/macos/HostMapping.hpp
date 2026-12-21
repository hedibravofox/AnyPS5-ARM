#ifndef PRX_LIBC_INCLUDE_SPECIFICS_MACOS_HOSTMAPPING_HPP
#define PRX_LIBC_INCLUDE_SPECIFICS_MACOS_HOSTMAPPING_HPP

#include <cstdint>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <stdexcept>
#include <string>

namespace HostMapping {

struct Mapping {
    std::uint64_t start;
    std::uint64_t end;
    bool readable = false;
    bool writable = false;
    bool executable = false;
    bool shared = false;
    std::uint64_t inode = 0;
};

template <typename Visit>
void Walk(std::uint64_t begin, std::uint64_t end, const char* caller, Visit&& visit) {
    for (auto cursor = begin; cursor < end;) {
        mach_vm_address_t start = cursor;
        mach_vm_size_t size = 0;
        natural_t depth = 0;
        vm_region_submap_info_data_64_t info{};
        kern_return_t status = KERN_SUCCESS;
        for (;;) {
            start = cursor;
            mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
            status = mach_vm_region_recurse(mach_task_self(), &start, &size, &depth, reinterpret_cast<vm_region_recurse_info_t>(&info), &count);
            if (status != KERN_SUCCESS || !info.is_submap) break;
            ++depth;
        }
        if (status == KERN_INVALID_ADDRESS) return;
        if (status != KERN_SUCCESS) throw std::runtime_error(std::string(caller) + ": mach_vm_region_recurse failed with " + std::to_string(status));
        if (start >= end) return;
        if (start + size <= cursor) throw std::runtime_error(std::string(caller) + ": mach_vm_region_recurse went backwards");
        visit(Mapping{start, start + size, (info.protection & VM_PROT_READ) != 0, (info.protection & VM_PROT_WRITE) != 0, (info.protection & VM_PROT_EXECUTE) != 0,
            info.share_mode == SM_SHARED || info.share_mode == SM_TRUESHARED || info.share_mode == SM_SHARED_ALIASED, info.external_pager != 0 ? 1u : 0u});
        cursor = start + size;
    }
}

}

#endif
