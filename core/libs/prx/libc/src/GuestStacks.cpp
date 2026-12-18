#include "prx/libc/include/GuestStacks.hpp"


namespace GuestStacks {
namespace {


}

void GuestStackRegister_nid_no_patch(const void* pointer, std::size_t bytes) {
    (void)pointer;
    (void)bytes;
}

void APS5_VABI GuestStackSwitch_nid_no_patch(std::uintptr_t stackPointer) {
    (void)stackPointer;
}


}
