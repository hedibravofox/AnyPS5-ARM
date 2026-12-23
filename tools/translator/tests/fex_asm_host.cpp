#include "../runtime/GuestState.hpp"

#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>

struct TranslatedFunction {
    std::uint64_t offset;
    void (*code)(GuestState*);
};

extern "C" {
extern std::uint8_t aps5_guest_image[];
extern const std::uint64_t aps5_guest_entry;
extern const TranslatedFunction aps5_guest_functions[];
extern const std::uint64_t aps5_guest_function_count;
}

namespace {

GuestState state {};

void Dump(const char* how) {
    std::printf("{\"end\":\"%s\",\"gpr\":[", how);
    for (unsigned i = 0; i < 16; ++i) std::printf("%s\"0x%" PRIx64 "\"", i ? "," : "", state.gpr[i]);
    std::printf("],\"ymm\":[");
    for (unsigned i = 0; i < 16; ++i) {
        std::uint64_t lanes[4];
        std::memcpy(lanes, state.ymm[i], sizeof(lanes));
        std::printf("%s[\"0x%" PRIx64 "\",\"0x%" PRIx64 "\",\"0x%" PRIx64 "\",\"0x%" PRIx64 "\"]", i ? "," : "", lanes[0], lanes[1], lanes[2], lanes[3]);
    }
    std::printf("],\"st\":[");
    for (unsigned i = 0; i < 8; ++i) {
        std::uint64_t bits;
        std::memcpy(&bits, &state.st[i], 8);
        std::printf("%s\"0x%" PRIx64 "\"", i ? "," : "", bits);
    }
    std::printf("],\"mmx\":[");
    for (unsigned i = 0; i < 8; ++i) std::printf("%s%u", i ? "," : "", state.mmx[i]);
    std::printf("],\"top\":%u,\"fsw\":%u,\"fcw\":%u,\"mxcsr\":%u,\"flags\":[%u,%u,%u,%u,%u,%u,%u]}\n", state.x87Top, state.fsw, state.fcw, state.mxcsr, state.cf, state.pf,
                state.af, state.zf, state.sf, state.of, state.df);
    std::fflush(stdout);
}

void Crashed(int signal) {
    std::fprintf(stderr, "signal %d\n", signal);
    _exit(5);
}

bool MapRegions(const char* path) {
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream fields(line);
        std::string kind;
        fields >> kind;
        if (kind == "region") {
            std::uint64_t address = 0, size = 0;
            fields >> std::hex >> address >> size;
            const auto page = static_cast<std::uint64_t>(getpagesize());
            const auto begin = address & ~(page - 1);
            const auto end = (address + size + page - 1) & ~(page - 1);
            mach_vm_address_t mapped = begin;
            if (mach_vm_allocate(mach_task_self(), &mapped, end - begin, VM_FLAGS_FIXED) != KERN_SUCCESS) {
                std::fprintf(stderr, "harness: cannot map 0x%" PRIx64 "\n", begin);
                return false;
            }
        } else if (kind == "data") {
            std::uint64_t address = 0;
            std::string bytes;
            fields >> std::hex >> address >> bytes;
            for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) reinterpret_cast<std::uint8_t*>(address)[i / 2] = static_cast<std::uint8_t>(std::stoul(bytes.substr(i, 2), nullptr, 16));
        }
    }
    return true;
}

}

extern "C" {

[[noreturn]] void aps5_trap(GuestState* guest, std::uint64_t address) {
    static_cast<void>(guest);
    if (*reinterpret_cast<const std::uint8_t*>(address) == 0xF4) {
        Dump("hlt");
        _exit(0);
    }
    std::fprintf(stderr, "trap at offset 0x%" PRIx64 "\n", address - reinterpret_cast<std::uint64_t>(aps5_guest_image));
    _exit(3);
}

[[noreturn]] void aps5_unsupported(GuestState* guest, std::uint64_t address) {
    static_cast<void>(guest);
    std::fprintf(stderr, "unsupported at offset 0x%" PRIx64 "\n", address - reinterpret_cast<std::uint64_t>(aps5_guest_image));
    _exit(4);
}

}

int aps5_fex_main(int argc, char** argv) {
    if (argc < 2 || !MapRegions(argv[1])) return 2;
    std::signal(SIGSEGV, Crashed);
    std::signal(SIGBUS, Crashed);
    std::signal(SIGILL, Crashed);
    std::signal(SIGFPE, Crashed);
    state.mxcsr = 0x1f80;
    state.fcw = 0x37f;
    for (std::uint64_t i = 0; i < aps5_guest_function_count; ++i) {
        if (aps5_guest_functions[i].offset != aps5_guest_entry) continue;
        aps5_guest_functions[i].code(&state);
        Dump("ret");
        return 0;
    }
    std::fprintf(stderr, "harness: no translated entry\n");
    return 2;
}

int main(int argc, char** argv) {
    return aps5_fex_main(argc, argv);
}
