#include <cstdint>
#include <cstdlib>

extern "C" void LibcCaptureRegisters(std::uintptr_t*);
extern "C" [[noreturn]] void LibcRestoreRegisters(const std::uintptr_t*);

#include <dlfcn.h>

extern "C" bool LibcCaptureGuestCaller(std::uintptr_t* registers) {
    using Capture = bool (*)(std::uint64_t*);
    static const auto capture = reinterpret_cast<Capture>(dlsym(RTLD_DEFAULT, "aps5_guest_unwind_capture"));
    return capture != nullptr && capture(reinterpret_cast<std::uint64_t*>(registers));
}

extern "C" bool LibcStepGuestHostFrame(std::uintptr_t* registers) {
    using Step = bool (*)(std::uint64_t*);
    static const auto step = reinterpret_cast<Step>(dlsym(RTLD_DEFAULT, "aps5_guest_unwind_host_frame"));
    return step == nullptr || step(reinterpret_cast<std::uint64_t*>(registers));
}

void LibcCaptureRegisters(std::uintptr_t*) { std::abort(); }

[[noreturn]] void LibcRestoreRegisters(const std::uintptr_t* registers) {
    using Resume = void (*)(const std::uint64_t*);
    static const auto resume = reinterpret_cast<Resume>(dlsym(RTLD_DEFAULT, "aps5_guest_unwind_resume"));
    if (resume != nullptr) resume(reinterpret_cast<const std::uint64_t*>(registers));
    std::abort();
}
