#include <cstdint>
#include <cstddef>
#include <stdexcept>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/include/Api.hpp"

namespace {


}

#if defined(__linux__)
extern "C" void* __tls_get_addr(void* index);
#endif
#if defined(__APPLE__)
// Guest modules on macOS carry their TLS descriptor as the module id (GuestTlsMacOs.cpp).
extern "C" void* Aps5GuestTlsGetAddr_nid_no_patch(const void* index);
#endif

extern "C" {

void* APS5_VABI __tls_get_addr_nid_postfix(const KernelTlsIndex* index) {
    if (index == nullptr) throw std::invalid_argument("__tls_get_addr: null TLS index or module");
    KernelTlsIndex host{};
    if (!GuestCopyInUnsynced_nid_no_patch(&host, index, sizeof(host)) || host.module == 0) throw std::invalid_argument("__tls_get_addr: null TLS index or module");
#if defined(__linux__)
    return __tls_get_addr(&host);
#elif defined(__APPLE__)
    return Aps5GuestTlsGetAddr_nid_no_patch(index);
#else
    NotImplemented_nid_no_patch("__tls_get_addr on this host");
    return nullptr;
#endif
}

}
