#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/JumpBuffer.hpp"
#include "prx/libc/include/general/AsmMacros.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>

static_assert(sizeof(GuestSignalSet) == 16);

namespace {
constexpr int MaximumSignal = 128;
constexpr int InvalidArgument = 22;
constexpr int BadAddress = 14;

bool ValidSignal(int signal) { return signal > 0 && signal <= MaximumSignal; }
std::size_t WordIndex(int signal) { return static_cast<std::size_t>(signal - 1) >> 5; }
std::uint32_t Bit(int signal) { return 1u << ((signal - 1) & 31); }
int RejectSignal() {
    *__error_nid_postfix() = InvalidArgument;
    return -1;
}
int Fault() {
    *__error_nid_postfix() = BadAddress;
    return -1;
}
int Fill(GuestSignalSet* set, std::uint32_t word) {
    const GuestSignalSet value{{word, word, word, word}};
    if (!GuestCopyOut_nid_no_patch(set, &value, sizeof(value))) return Fault();
    return 0;
}
}

extern "C" {
int APS5_VABI sigemptyset_nid_postfix(GuestSignalSet* set) {
    return Fill(set, 0);
}

int APS5_VABI sigfillset_nid_postfix(GuestSignalSet* set) {
    return Fill(set, ~0u);
}

int APS5_VABI sigaddset_nid_postfix(GuestSignalSet* set, int signal) {
    if (!ValidSignal(signal)) return RejectSignal();
    GuestSignalSet value;
    if (!GuestCopyIn_nid_no_patch(&value, set, sizeof(value))) return Fault();
    value.bits[WordIndex(signal)] |= Bit(signal);
    if (!GuestCopyOut_nid_no_patch(set, &value, sizeof(value))) return Fault();
    return 0;
}

int APS5_VABI sigdelset_nid_postfix(GuestSignalSet* set, int signal) {
    if (!ValidSignal(signal)) return RejectSignal();
    GuestSignalSet value;
    if (!GuestCopyIn_nid_no_patch(&value, set, sizeof(value))) return Fault();
    value.bits[WordIndex(signal)] &= ~Bit(signal);
    if (!GuestCopyOut_nid_no_patch(set, &value, sizeof(value))) return Fault();
    return 0;
}

int APS5_VABI sigismember_nid_postfix(const GuestSignalSet* set, int signal) {
    if (!ValidSignal(signal)) return RejectSignal();
    GuestSignalSet value;
    if (!GuestCopyIn_nid_no_patch(&value, set, sizeof(value))) return Fault();
    return (value.bits[WordIndex(signal)] & Bit(signal)) != 0 ? 1 : 0;
}
}
namespace {
constexpr std::size_t SignalMaskOffset = 72;
constexpr std::size_t SignalMaskSavedOffset = 88;
constexpr std::size_t SignalFcwOffset = 64;
constexpr int SignalBlock = 1;
constexpr int SignalSetMask = 3;
}

extern "C" {

int APS5_VABI sigsetjmp_nid_postfix(std::uint64_t* buffer, int saveMask) {
    auto* bytes = reinterpret_cast<unsigned char*>(buffer);
    std::memcpy(bytes + SignalMaskSavedOffset, &saveMask, sizeof(saveMask));
    if (saveMask != 0) _sigprocmask_nid_postfix(SignalBlock, nullptr, reinterpret_cast<GuestSignalSet*>(bytes + SignalMaskOffset));
    JumpBuffer::GuestJumpState state{};
    if (!JumpBuffer::GuestJumpCapture_nid_no_patch(&state)) NotImplemented_nid_no_patch(__func__);
    const std::uint64_t saved[8] = {state.returnAddress, state.rbx, state.rsp - 8, state.rbp, state.r12, state.r13, state.r14, state.r15};
    std::memcpy(bytes, saved, sizeof(saved));
    std::memcpy(bytes + SignalFcwOffset, &state.fcw, sizeof(state.fcw));
    return 0;
}

void APS5_VABI siglongjmp_nid_postfix(std::uint64_t* buffer, int value) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(buffer);
    std::int32_t saveMask = 0;
    std::memcpy(&saveMask, bytes + SignalMaskSavedOffset, sizeof(saveMask));
    if (saveMask != 0) _sigprocmask_nid_postfix(SignalSetMask, reinterpret_cast<const GuestSignalSet*>(bytes + SignalMaskOffset), nullptr);
    JumpBuffer::GuestJumpState current{};
    if (JumpBuffer::GuestJumpCapture_nid_no_patch(&current)) {
        std::uint64_t saved[8] = {};
        std::memcpy(saved, bytes, sizeof(saved));
        JumpBuffer::GuestJumpState state{saved[0], saved[1], saved[2] + 8, saved[3], saved[4], saved[5], saved[6], saved[7], current.mxcsr, current.fcw};
        std::memcpy(&state.fcw, bytes + SignalFcwOffset, sizeof(state.fcw));
        JumpBuffer::GuestJumpResume_nid_no_patch(&state, value);
    }
    NotImplemented_nid_no_patch(__func__);
}

}
