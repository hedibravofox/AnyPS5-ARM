#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_JUMPBUFFER_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_JUMPBUFFER_HPP

#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstdint>

namespace JumpBuffer {

using Sigprocmask = int (APS5_VABI*)(int how, const void* set, void* previousSet);

extern "C" {

void GuestSigprocmaskRegister_nid_no_patch(Sigprocmask sigprocmask);

#if defined(__aarch64__)
struct GuestJumpState {
    std::uint64_t returnAddress;
    std::uint64_t rbx;
    std::uint64_t rsp;
    std::uint64_t rbp;
    std::uint64_t r12, r13, r14, r15;
    std::uint32_t mxcsr;
    std::uint16_t fcw;
};

bool GuestJumpCapture_nid_no_patch(GuestJumpState* state);

void GuestJumpResume_nid_no_patch(const GuestJumpState* state, int value);
#endif

}

}

#endif
