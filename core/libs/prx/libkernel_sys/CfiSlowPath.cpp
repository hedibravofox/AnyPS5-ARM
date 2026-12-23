#include "prx/libkernel_sys/include/AdditionalExports.hpp"
#include "prx/libc/include/General.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace {

}

extern "C" {

void APS5_VABI __cfi_slowpath_nid_postfix(std::uint64_t callSiteTypeId, void* target) {
    static_cast<void>(callSiteTypeId);
    static_cast<void>(target);
    NotImplemented_nid_no_patch(__func__);
}

void APS5_VABI __cfi_slowpath_diag_nid_postfix(std::uint64_t callSiteTypeId, void* target, void* diagData) {
    static_cast<void>(callSiteTypeId);
    static_cast<void>(target);
    static_cast<void>(diagData);
    NotImplemented_nid_no_patch(__func__);
}

}
