#include <cstdint>
#include <cstddef>
#include <stdexcept>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/include/Api.hpp"

namespace {


}

// Guest modules on macOS carry their TLS descriptor as the module id (GuestTlsMacOs.cpp).
extern "C" void* Aps5GuestTlsGetAddr_nid_no_patch(const void* index);

extern "C" {

void* APS5_VABI __tls_get_addr_nid_postfix(const KernelTlsIndex* index) {
    if (index == nullptr) throw std::invalid_argument("__tls_get_addr: null TLS index or module");
    KernelTlsIndex host{};
    if (!GuestCopyInUnsynced_nid_no_patch(&host, index, sizeof(host)) || host.module == 0) throw std::invalid_argument("__tls_get_addr: null TLS index or module");
    return Aps5GuestTlsGetAddr_nid_no_patch(index);
}

}
