#if defined(__APPLE__) && defined(__aarch64__)
#include <cstdint>
#include <dlfcn.h>
#include <libunwind.h>
#include <unwind.h>

extern "C" _Unwind_Reason_Code __gxx_personality_v0(int, _Unwind_Action, std::uint64_t, _Unwind_Exception*, _Unwind_Context*);

extern "C" int LibcHostFramePersonality(int actions, std::uint64_t exceptionClass, void* exception, const std::uintptr_t* frame, std::uintptr_t* landing);

extern "C" _Unwind_Reason_Code LibcHostPersonality(int version, _Unwind_Action actions, std::uint64_t exceptionClass, _Unwind_Exception* exception, _Unwind_Context* context) {
    int beforeInstruction = 0;
    const std::uintptr_t ip = _Unwind_GetIPInfo(context, &beforeInstruction);
    const std::uintptr_t frame[4] = {_Unwind_GetLanguageSpecificData(context), _Unwind_GetRegionStart(context), ip, static_cast<std::uintptr_t>(beforeInstruction)};
    std::uintptr_t landing[3] = {};
    const int result = version == 1 ? LibcHostFramePersonality(actions, exceptionClass, exception, frame, landing) : -1;
    if (result < 0) return __gxx_personality_v0(version, actions, exceptionClass, exception, context);
    if (result == _URC_INSTALL_CONTEXT) {
        _Unwind_SetGR(context, 0, landing[0]);
        _Unwind_SetGR(context, 1, landing[1]);
        _Unwind_SetIP(context, landing[2]);
    }
    return static_cast<_Unwind_Reason_Code>(result);
}

asm(R"(
    .section __DATA,__interpose,interposing
    .p2align 3
    .quad _LibcHostPersonality
    .quad ___gxx_personality_v0
    .text
)");

namespace {

struct GuestRuntime {
    bool translated = false;
    std::uint64_t (*boundary)() = nullptr;
};

const GuestRuntime& Runtime() {
    static const GuestRuntime runtime = [] {
        GuestRuntime found;
        found.translated = dlsym(RTLD_DEFAULT, "aps5_guest_unwind_capture") != nullptr;
        found.boundary = reinterpret_cast<std::uint64_t (*)()>(dlsym(RTLD_DEFAULT, "aps5_host_call_boundary"));
        return found;
    }();
    return runtime;
}

bool HostHandler(_Unwind_Exception* exception, std::uint64_t boundary) {
    unw_context_t registers;
    unw_cursor_t cursor;
    if (unw_getcontext(&registers) != UNW_ESUCCESS || unw_init_local(&cursor, &registers) != UNW_ESUCCESS) return false;
    while (unw_step(&cursor) > 0) {
        unw_word_t sp = 0;
        if (unw_get_reg(&cursor, UNW_REG_SP, &sp) != UNW_ESUCCESS) return false;
        if (boundary != 0 && sp >= boundary) return false;
        unw_proc_info_t info {};
        if (unw_get_proc_info(&cursor, &info) != UNW_ESUCCESS) return false;
        if (info.handler == 0) continue;
        const auto personality = reinterpret_cast<_Unwind_Personality_Fn>(info.handler);
        const auto result = personality(1, _UA_SEARCH_PHASE, exception->exception_class, exception, reinterpret_cast<_Unwind_Context*>(&cursor));
        if (result == _URC_HANDLER_FOUND) return true;
        if (result != _URC_CONTINUE_UNWIND) return false;
    }
    return false;
}

}

extern "C" bool LibcRaiseToHostHandler(void* exception) {
    const auto& runtime = Runtime();
    if (runtime.translated && runtime.boundary == nullptr) return false;
    const auto boundary = runtime.translated ? runtime.boundary() : 0;
    auto* unwind = static_cast<_Unwind_Exception*>(exception);
    if (!HostHandler(unwind, boundary)) return false;
    _Unwind_RaiseException(unwind);
    return true;
}
#endif
