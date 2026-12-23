#include "prx/libkernel/include/Api.hpp"
#include <cstdint>
#include <cstddef>
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "prx/libc/include/GuestWriteWatch.hpp"
#include "prx/libc/include/CacheFlushEmulation.hpp"
#include "prx/libkernel/KernelErrors.hpp"
#include "prx/libkernel/Pthread/include/Pthread.hpp"
#include "prx/libkernel/Time/include/TimedWait.hpp"
#include "prx/libkernel/System/include/FaultSignals.hpp"
#include "prx/libkernel/System/include/UserContext.hpp"
#include <vector>
#include <algorithm>
#include <array>
#include <chrono>
#include <thread>
#include <condition_variable>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <system_error>
#include <pthread.h>
#ifdef __APPLE__
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <string_view>
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif
#include <unistd.h>
#ifdef __linux__
#include <string_view>
#include <dlfcn.h>
#include <link.h>
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 35))
#define LIBKERNEL_EXCEPTION_FIND_OBJECT 1
#endif
#endif


namespace {

using GuestMcontext = UserMcontext;
using GuestUcontext = UserUcontext;

using GuestExceptionHandler = void (APS5_VABI *)(int, void*);

constexpr std::array<int, 6> AllowedSignals{1, 4, 8, 10, 11, 30};
constexpr int RaisedSignal = 30;
constexpr int SignalIllegal = 4;
constexpr int SignalFloatingPoint = 8;
constexpr int SignalBus = 10;
constexpr int SignalSegmentation = 11;

constexpr std::uint32_t TrapPrivilegedInstruction = 1;
constexpr std::uint32_t TrapArithmetic = 6;
constexpr std::uint32_t TrapProtection = 9;
constexpr std::uint32_t TrapPage = 12;
constexpr std::uint32_t TrapAlignment = 14;
constexpr std::uint32_t TrapDivide = 18;
constexpr std::uint32_t TrapSegmentNotPresent = 26;
constexpr std::uint32_t TrapStack = 27;
constexpr std::uint32_t TrapSimd = 29;

constexpr std::uint64_t PageProtection = 0x1;
constexpr std::uint64_t PageWrite = 0x2;
constexpr std::uint64_t PageUser = 0x4;
constexpr std::uint64_t PageFetch = 0x10;

struct Trap {
    std::uint32_t number;
    std::uint64_t address;
    std::uint64_t error;
};

struct Fault {
    int signum;
    Trap trap;
};

std::array<std::atomic<void*>, 32> handlers{};
static_assert(std::atomic<void*>::is_always_lock_free);

bool Allowed(int signum) {
    for (const int allowed : AllowedSignals)
        if (allowed == signum) return true;
    return false;
}

GuestExceptionHandler Handler(int signum) {
    return reinterpret_cast<GuestExceptionHandler>(handlers[signum].load(std::memory_order_acquire));
}

constexpr std::size_t MxcsrOffset = 24;
constexpr std::size_t MxcsrMaskOffset = 28;
constexpr std::uint32_t DefaultMxcsrMask = 0xffbf;

std::uint32_t FpWord(const GuestMcontext& m, std::size_t offset) {
    std::uint32_t value = 0;
    std::memcpy(&value, reinterpret_cast<const unsigned char*>(m.fpstate) + offset, sizeof(value));
    return value;
}

void SetFpWord(GuestMcontext& m, std::size_t offset, std::uint32_t value) {
    std::memcpy(reinterpret_cast<unsigned char*>(m.fpstate) + offset, &value, sizeof(value));
}

char* AppendText(char* output, const char* text) {
    while (*text != '\0') *output++ = *text++;
    return output;
}

char* AppendHex(char* output, std::uint64_t value, std::size_t digits) {
    static constexpr char hexDigits[] = "0123456789abcdef";
    while (digits != 0) {
        --digits;
        *output++ = hexDigits[(value >> (digits * 4)) & 0xf];
    }
    return output;
}

char* AppendHexField(char* output, const char* name, std::uint64_t value, std::size_t digits) {
    return AppendHex(AppendText(output, name), value, digits);
}

void LogGuestExceptionContext(int signum, const GuestMcontext& context) {
    char buffer[768];
    char* output = AppendText(buffer, "[exception] guest context");
    output = AppendHexField(output, " signal=0x", static_cast<std::uint32_t>(signum), 2);
    output = AppendHexField(output, " rip=0x", context.rip, 16);
    output = AppendHexField(output, " rsp=0x", context.rsp, 16);
    output = AppendHexField(output, " rflags=0x", context.rflags, 16);
    output = AppendHexField(output, " trap=0x", context.trapno, 8);
    output = AppendHexField(output, " error=0x", context.err, 16);
    output = AppendHexField(output, " fault=0x", context.addr, 16);
    output = AppendHexField(output, " rax=0x", context.rax, 16);
    output = AppendHexField(output, " rbx=0x", context.rbx, 16);
    output = AppendHexField(output, " rcx=0x", context.rcx, 16);
    output = AppendHexField(output, " rdx=0x", context.rdx, 16);
    output = AppendHexField(output, " rsi=0x", context.rsi, 16);
    output = AppendHexField(output, " rdi=0x", context.rdi, 16);
    output = AppendHexField(output, " rbp=0x", context.rbp, 16);
    output = AppendHexField(output, " r8=0x", context.r8, 16);
    output = AppendHexField(output, " r9=0x", context.r9, 16);
    output = AppendHexField(output, " r10=0x", context.r10, 16);
    output = AppendHexField(output, " r11=0x", context.r11, 16);
    output = AppendHexField(output, " r12=0x", context.r12, 16);
    output = AppendHexField(output, " r13=0x", context.r13, 16);
    output = AppendHexField(output, " r14=0x", context.r14, 16);
    output = AppendHexField(output, " r15=0x", context.r15, 16);
    *output++ = '\n';
    const auto written = write(STDERR_FILENO, buffer, static_cast<std::size_t>(output - buffer));
    (void)written;
}

bool FaultSignal(int signum) {
    return signum == SignalIllegal || signum == SignalFloatingPoint || signum == SignalBus || signum == SignalSegmentation;
}

bool SiginfoFault(const Fault& fault) {
    const bool delivered = fault.signum == SignalSegmentation || fault.signum == SignalBus || (fault.signum == SignalFloatingPoint && fault.trap.number == TrapDivide);
    return delivered && SiginfoFaultHandlerInstalled(fault.signum);
}

std::int32_t SiginfoCode(int signum, const Trap& trap, std::int32_t hostCode) {
    if (signum == SignalSegmentation) return hostCode != 0 ? hostCode : (trap.error & PageProtection) != 0 ? 2 : 1;
    if (signum == SignalFloatingPoint && trap.number == TrapDivide) return 2;
    return trap.number == TrapAlignment ? 1 : 3;
}

void CallHandler(GuestExceptionHandler handler, int signum, GuestUcontext& ucontext, const Trap& trap = {}, bool siginfo = false, std::int32_t hostCode = 0) {
    auto& m = ucontext.mcontext;
    m.trapno = trap.number;
    m.addr = trap.address;
    m.err = trap.error;
    m.fpformat = FpFormatXmm;
    m.ownedfp = FpOwnedFpu;
    const std::uint32_t mxcsrMask = FpWord(m, MxcsrMaskOffset);
    LogGuestExceptionContext(signum, m);
    if (siginfo) RunSiginfoFaultHandler(signum, SiginfoCode(signum, trap, hostCode), trap.number == TrapPage ? trap.address : m.rip, trap.number, &ucontext);
    else handler(signum, &ucontext);
    SetFpWord(m, MxcsrOffset, FpWord(m, MxcsrOffset) & (mxcsrMask != 0 ? mxcsrMask : DefaultMxcsrMask));
    SetFpWord(m, MxcsrMaskOffset, mxcsrMask);
}

constexpr int HostSignal = SIGUSR1;
constexpr std::size_t FxsaveRegisterBytes = 416;

#if defined(__APPLE__) && defined(__aarch64__)
void FromHost(const mcontext_t&, GuestMcontext&) { NotImplemented_nid_no_patch("the guest's register context of an exception on arm64"); }

void ToHost(const GuestMcontext&, mcontext_t&) { NotImplemented_nid_no_patch("the guest's register context of an exception on arm64"); }

struct GuestContext {
    std::uint64_t gpr[16];
    std::uint64_t rip;
    std::uint64_t rflags;
    alignas(16) std::uint8_t fxsave[512];
};

static_assert(offsetof(GuestContext, rip) == 128 && offsetof(GuestContext, fxsave) == 144 && sizeof(GuestContext) == 656);

constexpr std::array<std::uint64_t GuestMcontext::*, 16> GuestRegisters {
    &GuestMcontext::rax, &GuestMcontext::rcx, &GuestMcontext::rdx, &GuestMcontext::rbx, &GuestMcontext::rsp, &GuestMcontext::rbp, &GuestMcontext::rsi, &GuestMcontext::rdi,
    &GuestMcontext::r8, &GuestMcontext::r9, &GuestMcontext::r10, &GuestMcontext::r11, &GuestMcontext::r12, &GuestMcontext::r13, &GuestMcontext::r14, &GuestMcontext::r15,
};
constexpr std::uint64_t UserCodeSelector = 0x43;

struct InterruptRuntime {
    void (*interrupt)(void*, void (*)(GuestContext*)) = nullptr;
    bool (*claimFault)(int, void*) = nullptr;
};

const InterruptRuntime& Runtime() {
    static const InterruptRuntime runtime {
        reinterpret_cast<void (*)(void*, void (*)(GuestContext*))>(dlsym(RTLD_DEFAULT, "aps5_guest_interrupt")),
        reinterpret_cast<bool (*)(int, void*)>(dlsym(RTLD_DEFAULT, "aps5_guest_claim_fault")),
    };
    return runtime;
}
#elif defined(__APPLE__)
// macOS's mcontext_t points at the thread state; __fs starts with two reserved words and then
// holds the FXSAVE image from __fpu_fcw on.
using HostFloatState = decltype(std::declval<mcontext_t>()->__fs);

constexpr std::size_t FxsaveImageOffset = offsetof(HostFloatState, __fpu_fcw);
static_assert(offsetof(HostFloatState, __fpu_mxcsr) - FxsaveImageOffset == 24 && offsetof(HostFloatState, __fpu_xmm0) - FxsaveImageOffset == 160
    && offsetof(HostFloatState, __fpu_xmm15) + 16 - FxsaveImageOffset == FxsaveRegisterBytes, "the Darwin float state is not an FXSAVE image");
constexpr std::size_t FxsaveImageBytes = 512;

void FromHost(const mcontext_t& host, GuestMcontext& m) {
    const auto& g = host->__ss;
    m.rdi = g.__rdi;
    m.rsi = g.__rsi;
    m.rdx = g.__rdx;
    m.rcx = g.__rcx;
    m.r8 = g.__r8;
    m.r9 = g.__r9;
    m.rax = g.__rax;
    m.rbx = g.__rbx;
    m.rbp = g.__rbp;
    m.r10 = g.__r10;
    m.r11 = g.__r11;
    m.r12 = g.__r12;
    m.r13 = g.__r13;
    m.r14 = g.__r14;
    m.r15 = g.__r15;
    m.rip = g.__rip;
    m.rsp = g.__rsp;
    m.rflags = g.__rflags;
    m.cs = g.__cs & 0xffffu;
    m.ss = 0;
    m.len = sizeof(GuestMcontext);
    static_assert(FxsaveImageBytes <= sizeof(m.fpstate));
    std::memcpy(m.fpstate, reinterpret_cast<const unsigned char*>(&host->__fs) + FxsaveImageOffset, FxsaveImageBytes);
}

void ToHost(const GuestMcontext& m, mcontext_t& host) {
    auto& g = host->__ss;
    g.__rdi = m.rdi;
    g.__rsi = m.rsi;
    g.__rdx = m.rdx;
    g.__rcx = m.rcx;
    g.__r8 = m.r8;
    g.__r9 = m.r9;
    g.__rax = m.rax;
    g.__rbx = m.rbx;
    g.__rbp = m.rbp;
    g.__r10 = m.r10;
    g.__r11 = m.r11;
    g.__r12 = m.r12;
    g.__r13 = m.r13;
    g.__r14 = m.r14;
    g.__r15 = m.r15;
    g.__rip = m.rip;
    g.__rsp = m.rsp;
    g.__rflags = m.rflags;
    std::memcpy(reinterpret_cast<unsigned char*>(&host->__fs) + FxsaveImageOffset, m.fpstate, FxsaveRegisterBytes);
}
#else
void FromHost(const mcontext_t& host, GuestMcontext& m) {
    const auto* g = host.gregs;
    m.rdi = g[REG_RDI];
    m.rsi = g[REG_RSI];
    m.rdx = g[REG_RDX];
    m.rcx = g[REG_RCX];
    m.r8 = g[REG_R8];
    m.r9 = g[REG_R9];
    m.rax = g[REG_RAX];
    m.rbx = g[REG_RBX];
    m.rbp = g[REG_RBP];
    m.r10 = g[REG_R10];
    m.r11 = g[REG_R11];
    m.r12 = g[REG_R12];
    m.r13 = g[REG_R13];
    m.r14 = g[REG_R14];
    m.r15 = g[REG_R15];
    m.rip = g[REG_RIP];
    m.rsp = g[REG_RSP];
    m.rflags = g[REG_EFL];
    m.cs = static_cast<std::uint64_t>(g[REG_CSGSFS]) & 0xffffu;
    m.ss = static_cast<std::uint64_t>(g[REG_CSGSFS]) >> 48;
    m.len = sizeof(GuestMcontext);
    static_assert(sizeof(*host.fpregs) <= sizeof(m.fpstate) && FxsaveRegisterBytes <= sizeof(*host.fpregs));
    if (host.fpregs != nullptr) std::memcpy(m.fpstate, host.fpregs, sizeof(*host.fpregs));
}

void ToHost(const GuestMcontext& m, mcontext_t& host) {
    auto* g = host.gregs;
    g[REG_RDI] = static_cast<greg_t>(m.rdi);
    g[REG_RSI] = static_cast<greg_t>(m.rsi);
    g[REG_RDX] = static_cast<greg_t>(m.rdx);
    g[REG_RCX] = static_cast<greg_t>(m.rcx);
    g[REG_R8] = static_cast<greg_t>(m.r8);
    g[REG_R9] = static_cast<greg_t>(m.r9);
    g[REG_RAX] = static_cast<greg_t>(m.rax);
    g[REG_RBX] = static_cast<greg_t>(m.rbx);
    g[REG_RBP] = static_cast<greg_t>(m.rbp);
    g[REG_R10] = static_cast<greg_t>(m.r10);
    g[REG_R11] = static_cast<greg_t>(m.r11);
    g[REG_R12] = static_cast<greg_t>(m.r12);
    g[REG_R13] = static_cast<greg_t>(m.r13);
    g[REG_R14] = static_cast<greg_t>(m.r14);
    g[REG_R15] = static_cast<greg_t>(m.r15);
    g[REG_RIP] = static_cast<greg_t>(m.rip);
    g[REG_RSP] = static_cast<greg_t>(m.rsp);
    g[REG_EFL] = static_cast<greg_t>(m.rflags);
    if (host.fpregs != nullptr) std::memcpy(host.fpregs, m.fpstate, FxsaveRegisterBytes);
}
#endif

GuestExceptionHandler RaisedHandler() {
    const auto handler = Handler(RaisedSignal);
    if (handler == nullptr) {
        static constexpr char message[] = "sceKernelRaiseException: the handler was removed before the signal was delivered\n";
        const auto written = write(STDERR_FILENO, message, sizeof(message) - 1);
        (void)written;
        std::abort();
    }
    return handler;
}

#if defined(__APPLE__) && defined(__aarch64__)
void DeliverToGuest(GuestContext* guest) {
    sigset_t raised;
    sigset_t previous;
    sigemptyset(&raised);
    sigaddset(&raised, HostSignal);
    pthread_sigmask(SIG_BLOCK, &raised, &previous);
    GuestUcontext ucontext{};
    auto& m = ucontext.mcontext;
    for (std::size_t i = 0; i < GuestRegisters.size(); ++i) m.*GuestRegisters[i] = guest->gpr[i];
    m.rip = guest->rip;
    m.rflags = guest->rflags;
    m.cs = UserCodeSelector;
    m.len = sizeof(GuestMcontext);
    static_assert(sizeof(guest->fxsave) <= sizeof(m.fpstate));
    std::memcpy(m.fpstate, guest->fxsave, sizeof(guest->fxsave));
    CallHandler(RaisedHandler(), RaisedSignal, ucontext);
    for (std::size_t i = 0; i < GuestRegisters.size(); ++i) guest->gpr[i] = m.*GuestRegisters[i];
    guest->rip = m.rip;
    guest->rflags = m.rflags;
    std::memcpy(guest->fxsave, m.fpstate, FxsaveRegisterBytes);
    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
}

void Deliver(int signum, siginfo_t*, void* context) {
    if (TimedWait::DeferDelivery(signum)) return;
    if (Runtime().interrupt == nullptr) NotImplemented_nid_no_patch("the guest's register context of an exception on arm64");
    Runtime().interrupt(context, DeliverToGuest);
}
#else
void Deliver(int signum, siginfo_t*, void* context) {
    if (TimedWait::DeferDelivery(signum)) return;
    const auto handler = RaisedHandler();
    auto& host = static_cast<ucontext_t*>(context)->uc_mcontext;
    GuestUcontext ucontext{};
    FromHost(host, ucontext.mcontext);
    CallHandler(handler, RaisedSignal, ucontext);
    ToHost(ucontext.mcontext, host);
}
#endif

#if defined(__linux__) || defined(__APPLE__)
constexpr std::array<int, 4> FaultSignals{SIGSEGV, SIGBUS, SIGILL, SIGFPE};
#ifdef __linux__
constexpr greg_t VectorDivide = 0;
constexpr greg_t VectorInvalidOpcode = 6;
constexpr greg_t VectorSegmentNotPresent = 11;
constexpr greg_t VectorStack = 12;
constexpr greg_t VectorProtection = 13;
constexpr greg_t VectorPage = 14;
constexpr greg_t VectorFloatingPoint = 16;
constexpr greg_t VectorAlignment = 17;
constexpr greg_t VectorSimd = 19;
constexpr std::string_view GuestModuleSuffix = ".guest.prx";

std::array<struct sigaction, FaultSignals.size()> previousFaultActions{};

bool Classify(int hostSignal, const mcontext_t& host, Fault& fault) {
    const auto* g = host.gregs;
    const auto error = static_cast<std::uint64_t>(g[REG_ERR]);
    switch (g[REG_TRAPNO]) {
    case VectorDivide:
        fault = {SignalFloatingPoint, {TrapDivide, 0, 0}};
        return hostSignal == SIGFPE;
    case VectorInvalidOpcode:
        fault = {SignalIllegal, {TrapPrivilegedInstruction, 0, 0}};
        return hostSignal == SIGILL;
    case VectorSegmentNotPresent:
        fault = {SignalBus, {TrapSegmentNotPresent, 0, error}};
        return true;
    case VectorStack:
        fault = {SignalBus, {TrapStack, 0, error}};
        return true;
    case VectorProtection:
        fault = {SignalBus, {TrapProtection, 0, error}};
        return true;
    case VectorPage:
        fault = {hostSignal == SIGBUS ? SignalBus : SignalSegmentation, {TrapPage, static_cast<std::uint64_t>(g[REG_CR2]), error}};
        return hostSignal == SIGSEGV || hostSignal == SIGBUS;
    case VectorFloatingPoint:
        fault = {SignalFloatingPoint, {TrapArithmetic, 0, 0}};
        return hostSignal == SIGFPE;
    case VectorAlignment:
        fault = {SignalBus, {TrapAlignment, 0, error}};
        return true;
    case VectorSimd:
        fault = {SignalFloatingPoint, {TrapSimd, 0, 0}};
        return hostSignal == SIGFPE;
    default:
        return false;
    }
}

bool GuestCode(std::uintptr_t rip) {
    if (GuestArena::GuestArenaContains_nid_postfix(reinterpret_cast<const void*>(rip), 1)) return true;
#ifdef LIBKERNEL_EXCEPTION_FIND_OBJECT
    dl_find_object object{};
    if (_dl_find_object(reinterpret_cast<void*>(rip), &object) != 0) return false;
    const link_map* native = object.dlfo_link_map;
#else
    Dl_info symbol{};
    link_map* native = nullptr;
    if (!dladdr1(reinterpret_cast<const void*>(rip), &symbol, reinterpret_cast<void**>(&native), RTLD_DL_LINKMAP)) return false;
#endif
    if (!native) return false;
    const std::string_view name = native->l_name ? native->l_name : "";
    return name.empty() || name.ends_with(GuestModuleSuffix);
}

std::uintptr_t HostRip(const mcontext_t& host) {
    return static_cast<std::uintptr_t>(host.gregs[REG_RIP]);
}
#else
// macOS reports the x86 vector, error code and fault address in the exception state, also under
// Rosetta, which leaves out the present bit of the page-fault error code and reports a load from a
// non-canonical address as a page fault at it, where x86 raises a general protection fault.
constexpr unsigned VectorDivide = 0;
constexpr unsigned VectorInvalidOpcode = 6;
constexpr unsigned VectorSegmentNotPresent = 11;
constexpr unsigned VectorStack = 12;
constexpr unsigned VectorProtection = 13;
constexpr unsigned VectorPage = 14;
constexpr unsigned VectorFloatingPoint = 16;
constexpr unsigned VectorAlignment = 17;
constexpr unsigned VectorSimd = 19;
constexpr std::string_view GuestModuleSuffix = ".guest.prx";

std::array<struct sigaction, FaultSignals.size()> previousFaultActions{};
const void* mainImage = nullptr;

bool Canonical(std::uint64_t address) {
    const auto high = address >> 47;
    return high == 0 || high == 0x1ffff;
}

#if defined(__aarch64__)
bool Classify(int hostSignal, const siginfo_t& info, const mcontext_t& host, Fault& fault) {
    const auto& state = host->__es;
    const auto syndrome = static_cast<std::uint64_t>(state.__esr);
    const unsigned exceptionClass = static_cast<unsigned>((syndrome >> 26) & 0x3f);
    const bool dataAbort = exceptionClass == 0x24 || exceptionClass == 0x25;
    const bool alignment = exceptionClass == 0x22 || exceptionClass == 0x26 || (dataAbort && (syndrome & 0x3f) == 0x21);
    if (alignment) {
        fault = {SignalBus, {TrapAlignment, 0, 0}};
        return true;
    }
    if (hostSignal == SIGSEGV || hostSignal == SIGBUS) {
        const std::uint64_t address = state.__far;
        if (!Canonical(address)) {
            fault = {SignalBus, {TrapProtection, 0, 0}};
            return true;
        }
        const bool present = hostSignal == SIGBUS || info.si_code == SEGV_ACCERR;
        const bool write = dataAbort && ((syndrome >> 6) & 1) != 0;
        const bool fetch = exceptionClass == 0x20 || exceptionClass == 0x21;
        fault = {SignalSegmentation, {TrapPage, address, PageUser | (write ? PageWrite : 0) | (fetch ? PageFetch : 0) | (present ? PageProtection : 0)}};
        return true;
    }
    if (hostSignal == SIGILL) {
        fault = {SignalIllegal, {TrapPrivilegedInstruction, 0, 0}};
        return true;
    }
    if (hostSignal == SIGFPE) NotImplemented_nid_no_patch("the kind of an arithmetic fault in translated guest code on arm64");
    return false;
}
#else
bool Classify(int hostSignal, const siginfo_t& info, const mcontext_t& host, Fault& fault) {
    const auto& state = host->__es;
    const std::uint64_t error = state.__err;
    switch (state.__trapno) {
    case VectorDivide:
        fault = {SignalFloatingPoint, {TrapDivide, 0, 0}};
        return hostSignal == SIGFPE;
    case VectorInvalidOpcode:
        fault = {SignalIllegal, {TrapPrivilegedInstruction, 0, 0}};
        return hostSignal == SIGILL;
    case VectorSegmentNotPresent:
        fault = {SignalBus, {TrapSegmentNotPresent, 0, error}};
        return true;
    case VectorStack:
        fault = {SignalBus, {TrapStack, 0, error}};
        return true;
    case VectorProtection:
        fault = {SignalBus, {TrapProtection, 0, error}};
        return true;
    case VectorPage: {
        if (hostSignal != SIGSEGV && hostSignal != SIGBUS) return false;
        if (!Canonical(state.__faultvaddr)) {
            fault = {SignalBus, {TrapProtection, 0, 0}};
            return true;
        }
        // macOS raises SIGBUS, or SIGSEGV with SEGV_ACCERR, for a mapped page whose protection refused
        // the access: FreeBSD's SIGSEGV with the present bit.
        const bool present = hostSignal == SIGBUS || info.si_code == SEGV_ACCERR;
        fault = {SignalSegmentation, {TrapPage, state.__faultvaddr, error | PageUser | (present ? PageProtection : 0)}};
        return true;
    }
    case VectorFloatingPoint:
        fault = {SignalFloatingPoint, {TrapArithmetic, 0, 0}};
        return hostSignal == SIGFPE;
    case VectorAlignment:
        fault = {SignalBus, {TrapAlignment, 0, error}};
        return true;
    case VectorSimd:
        fault = {SignalFloatingPoint, {TrapSimd, 0, 0}};
        return hostSignal == SIGFPE;
    default:
        return false;
    }
}
#endif

bool GuestCode(std::uintptr_t rip) {
    if (GuestArena::GuestArenaContains_nid_postfix(reinterpret_cast<const void*>(rip), 1)) return true;
    Dl_info symbol{};
    if (dladdr(reinterpret_cast<const void*>(rip), &symbol) == 0 || symbol.dli_fbase == nullptr) return false;
    if (symbol.dli_fbase == mainImage) return true;
    const std::string_view name = symbol.dli_fname ? symbol.dli_fname : "";
    return name.ends_with(GuestModuleSuffix);
}

std::uintptr_t HostRip(const mcontext_t& host) {
#if defined(__aarch64__)
    return static_cast<std::uintptr_t>(__darwin_arm_thread_state64_get_pc(host->__ss));
#else
    return static_cast<std::uintptr_t>(host->__ss.__rip);
#endif
}
#endif

void ChainFault(int hostSignal, siginfo_t* info, void* context) {
    for (std::size_t i = 0; i < FaultSignals.size(); ++i) {
        if (FaultSignals[i] != hostSignal) continue;
        const auto& previous = previousFaultActions[i];
        if ((previous.sa_flags & SA_SIGINFO) != 0 && previous.sa_sigaction != nullptr) {
            previous.sa_sigaction(hostSignal, info, context);
            return;
        }
        if (previous.sa_handler != SIG_DFL && previous.sa_handler != SIG_IGN && previous.sa_handler != nullptr) {
            previous.sa_handler(hostSignal);
            return;
        }
        if (info->si_code <= 0 && previous.sa_handler == SIG_IGN) return;
    }
    ::signal(hostSignal, SIG_DFL);
    if (info->si_code <= 0) ::raise(hostSignal);
}

void DeliverFault(int hostSignal, siginfo_t* info, void* context) {
    auto& host = static_cast<ucontext_t*>(context)->uc_mcontext;
#if defined(__linux__) && defined(__x86_64__)
    // CLFLUSHOPT or CLWB on a host without them runs as CLFLUSH before any guest handler sees it (#127),
    // as libc's own SIGILL handler does when no guest handler is installed.
    if (hostSignal == SIGILL && info->si_code > 0 && cache_flush::EmulateContext(host)) return;
#endif
    Fault fault{};
#if defined(__APPLE__) && defined(__aarch64__)
    if (Runtime().claimFault != nullptr && Runtime().claimFault(hostSignal, context)) return;
#endif
#ifdef __APPLE__
    const bool deliverable = info->si_code > 0 && Classify(hostSignal, *info, host, fault);
    const auto handler = deliverable ? Handler(fault.signum) : nullptr;
    const bool siginfo = deliverable && handler == nullptr && SiginfoFault(fault);
    // The write watch owns SIGSEGV and SIGBUS on macOS: a fault it takes never reaches a handler, nor a
    // guest siginfo handler. Without either the fault goes to it below, as the handler installed before
    // this one.
    if ((handler != nullptr || siginfo) && (hostSignal == SIGSEGV || hostSignal == SIGBUS) && GuestWriteWatch::GuestWriteWatchClaimFault_nid_postfix(info, context)) return;
#else
    const bool deliverable = info->si_code > 0 && Classify(hostSignal, host, fault);
    if (deliverable && fault.trap.number == TrapPage && GuestWriteWatch::GuestWriteWatchHandleFault_nid_postfix(fault.trap.address)) return;
    const auto handler = deliverable ? Handler(fault.signum) : nullptr;
    const bool siginfo = deliverable && handler == nullptr && SiginfoFault(fault);
#endif
    if ((handler == nullptr && !siginfo) || !GuestCode(HostRip(host))) {
        ChainFault(hostSignal, info, context);
        return;
    }
    GuestUcontext ucontext{};
    FromHost(host, ucontext.mcontext);
    const bool hostClassified = hostSignal == SIGSEGV && fault.signum == SignalSegmentation && (info->si_code == SEGV_MAPERR || info->si_code == SEGV_ACCERR);
    CallHandler(handler, fault.signum, ucontext, fault.trap, siginfo, hostClassified ? info->si_code : 0);
    ToHost(ucontext.mcontext, host);
}

struct sigaction FaultAction() {
    struct sigaction action{};
    action.sa_sigaction = DeliverFault;
    action.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&action.sa_mask);
    return action;
}

void InstallFaultDelivery() {
    static const bool installed = [] {
#ifdef __APPLE__
        mainImage = _dyld_get_image_header(0);
#if defined(__aarch64__)
        Runtime();
#endif
        // The write watch installs its handler when it is first used; started first, it stays behind
        // this one, which offers it SIGSEGV and SIGBUS before a guest handler.
        GuestWriteWatch::GuestWriteWatchAvailable_nid_postfix();
#endif
        const auto action = FaultAction();
        for (std::size_t i = 0; i < FaultSignals.size(); ++i)
            if (sigaction(FaultSignals[i], &action, &previousFaultActions[i]) != 0)
                throw std::system_error(errno, std::generic_category(), "sceKernelInstallExceptionHandler: cannot install the host fault handler");
        return true;
    }();
    (void)installed;
}

void RebindFaultDelivery(int hostSignal, void (*superseded)(int)) {
    for (std::size_t i = 0; i < FaultSignals.size(); ++i) {
        auto& previous = previousFaultActions[i];
        if (FaultSignals[i] == hostSignal && (previous.sa_flags & SA_SIGINFO) == 0 && previous.sa_handler == superseded) previous.sa_handler = SIG_DFL;
    }
    struct sigaction current{};
    if (sigaction(hostSignal, nullptr, &current) != 0)
        throw std::system_error(errno, std::generic_category(), "sigaction: cannot read the host fault handler");
    if ((current.sa_flags & SA_SIGINFO) != 0 && current.sa_sigaction == DeliverFault) return;
    const auto action = FaultAction();
    if (sigaction(hostSignal, &action, nullptr) != 0)
        throw std::system_error(errno, std::generic_category(), "sigaction: cannot install the host fault handler");
}
#endif

void InstallDelivery() {
    static const bool installed = [] {
#if defined(__APPLE__) && defined(__aarch64__)
        Runtime();
#endif
        struct sigaction action{};
        action.sa_sigaction = Deliver;
        action.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&action.sa_mask);
        if (sigaction(HostSignal, &action, nullptr) != 0)
            throw std::system_error(errno, std::generic_category(), "sceKernelRaiseException: cannot install the host signal handler");
        return true;
    }();
    (void)installed;
}

bool Send(Pthread thread) {
    const int result = pthread_kill(thread->hostThread, HostSignal);
    if (result == ESRCH) return false;
    if (result != 0) throw std::system_error(result, std::generic_category(), "sceKernelRaiseException: cannot signal the target thread");
    return true;
}

class HostSignalBlock {
public:
    HostSignalBlock() {
        sigset_t blocked;
        sigemptyset(&blocked);
        sigaddset(&blocked, HostSignal);
        pthread_sigmask(SIG_BLOCK, &blocked, &previous);
    }
    ~HostSignalBlock() { pthread_sigmask(SIG_SETMASK, &previous, nullptr); }
    HostSignalBlock(const HostSignalBlock&) = delete;
    HostSignalBlock& operator=(const HostSignalBlock&) = delete;

private:
    sigset_t previous;
};

bool RaiseOn(Pthread thread) {
    InstallDelivery();
    if (thread == scePthreadSelf()) return Send(thread);
    HostSignalBlock block;
    const auto live = LockLiveGuestThread(thread);
    if (!live.owns_lock()) return false;
    std::lock_guard lock(thread->_join_mtx);
    if (thread->_finished.load(std::memory_order_acquire)) return false;
    return Send(thread);
}

}


void InstallSiginfoFaultDelivery(int guest, void (*dispatcher)(int)) {
#if defined(__linux__)
    InstallFaultDelivery();
#endif
#ifdef __linux__
    if (guest == SignalFloatingPoint) RebindFaultDelivery(SIGFPE, dispatcher);
#else
    static_cast<void>(guest);
    static_cast<void>(dispatcher);
#endif
}

extern "C" {

int APS5_VABI sceKernelInstallExceptionHandler(int signum, void* handler) {
 if (!Allowed(signum) || handler == nullptr) return SCE_KERNEL_ERROR_EINVAL;
 void* expected = nullptr;
 if (!handlers[signum].compare_exchange_strong(expected, handler, std::memory_order_acq_rel)) return SCE_KERNEL_ERROR_EAGAIN;
#if defined(__linux__) || defined(__APPLE__)
 if (FaultSignal(signum)) InstallFaultDelivery();
#endif
 return 0;
}

int APS5_VABI sceKernelRemoveExceptionHandler(int signum) {
 if (!Allowed(signum)) return SCE_KERNEL_ERROR_EINVAL;
 handlers[signum].store(nullptr, std::memory_order_release);
 return 0;
}


int APS5_VABI sceKernelRaiseException(Pthread thread, int signum) {
 if (signum != RaisedSignal) return SCE_KERNEL_ERROR_EINVAL;
 if (thread == nullptr || !GuestThreadIsLive(thread)) return SCE_KERNEL_ERROR_ESRCH;
 const auto handler = Handler(signum);
 if (handler == nullptr) throw std::runtime_error("sceKernelRaiseException: no handler installed for the signal");
 return RaiseOn(thread) ? 0 : SCE_KERNEL_ERROR_ESRCH;
}

void APS5_VABI sceKernelDebugRaiseException(int c1, int c2) {
    APS5_LOG_OUT("sceKernelDebugRaiseException c1=0x%08x c2=0x%08x caller=%p", static_cast<unsigned>(c1), static_cast<unsigned>(c2), __builtin_return_address(0));
}

void APS5_VABI sceKernelDebugRaiseExceptionOnReleaseMode(int c1, int c2) {
    APS5_LOG_OUT("sceKernelDebugRaiseExceptionOnReleaseMode c1=0x%08x c2=0x%08x caller=%p", static_cast<unsigned>(c1), static_cast<unsigned>(c2), __builtin_return_address(0));
}

}
