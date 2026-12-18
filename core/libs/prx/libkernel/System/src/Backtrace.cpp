#include "prx/libkernel/include/Api.hpp"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "prx/libc/include/general/VabiMacros.hpp"

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#include <execinfo.h>
#endif

namespace {

constexpr int MaxFrames = 128;
constexpr int FramesToSkip = 2;
constexpr char GuestSuffix[] = ".guest.prx";

struct Frame {
    std::uintptr_t address;
    std::uintptr_t moduleBase;
    std::string module;
    std::string symbol;
};


void TrimModule(std::string& module) {
    if (const auto slash = module.find_last_of("/\\"); slash != std::string::npos) module.erase(0, slash + 1);
    if (module.size() > sizeof(GuestSuffix) - 1
        && module.compare(module.size() - (sizeof(GuestSuffix) - 1), std::string::npos, GuestSuffix) == 0) {
        module.resize(module.size() - (sizeof(GuestSuffix) - 1));
    }
}

std::vector<Frame> CaptureFrames(void* caller) {
    void* addresses[MaxFrames] = {};
#if defined(__linux__) || defined(__APPLE__)
    const int captured = backtrace(addresses, MaxFrames);
#else
    const int captured = 0;
#endif
    int first = FramesToSkip;
    for (int index = 0; index < captured; ++index) {
        if (addresses[index] != caller) continue;
        first = index;
        break;
    }
    std::vector<Frame> frames;
    for (int index = first; index < captured; ++index) {
        Frame frame{reinterpret_cast<std::uintptr_t>(addresses[index]), 0, {}, "NoName"};
#if defined(__linux__) || defined(__APPLE__)
        Dl_info info{};
        if (dladdr(addresses[index], &info) == 0 || info.dli_fbase == nullptr || info.dli_fname == nullptr) continue;
        frame.moduleBase = reinterpret_cast<std::uintptr_t>(info.dli_fbase);
        frame.module = info.dli_fname;
        if (info.dli_sname != nullptr) frame.symbol = info.dli_sname;
#endif
        TrimModule(frame.module);
        frames.push_back(std::move(frame));
    }
    return frames;
}

void PrintFrames(const std::vector<Frame>& frames) {
    std::fprintf(stderr, "backtrace:\n");
    int index = 0;
    for (const auto& frame : frames) {
        const std::uintptr_t offset = frame.address - frame.moduleBase;
        std::fprintf(stderr, "[%d]    0x%llx => %s%s+0x%llx\n", index++, static_cast<unsigned long long>(frame.address),
                     frame.symbol.c_str(), frame.module.c_str(), static_cast<unsigned long long>(offset));
    }
    std::fprintf(stderr, "[%d]    0x0 => NoName+0x0\n", index);
    std::fflush(stderr);
}

}

extern "C" {

int APS5_VABI sceKernelPrintBacktraceWithModuleInfo(void) {
    PrintFrames(CaptureFrames(__builtin_return_address(0)));
    return 0;
}

}
