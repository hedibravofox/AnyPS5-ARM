#pragma once

// The last line a dying process writes to the game log: which host signal ended it, the faulting
// address, the instruction and the image it belongs to. A fault nobody handles otherwise leaves the
// log ending mid-run, which reads like a hang or a silent exit. Only write(2) and dladdr are used.
#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <iterator>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/ucontext.h>

namespace FatalLine {

// The host standard error, which moves when the title points descriptor 2 elsewhere.
inline std::atomic<int> logDescriptor{STDERR_FILENO};

inline std::atomic<void (*)(std::uintptr_t, std::size_t)> describeWrites{nullptr};

inline char* Append(char* out, char* end, const char* text) {
    while (*text != '\0' && out < end) *out++ = *text++;
    return out;
}

inline char* AppendHex(char* out, char* end, std::uint64_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    out = Append(out, end, "0x");
    char reversed[16];
    int count = 0;
    do {
        reversed[count++] = digits[value & 0xf];
        value >>= 4;
    } while (value != 0 && count < 16);
    while (count > 0 && out < end) *out++ = reversed[--count];
    return out;
}

inline char* AppendDecimal(char* out, char* end, unsigned value) {
    char reversed[10];
    int count = 0;
    do {
        reversed[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value != 0 && count < 10);
    while (count > 0 && out < end) *out++ = reversed[--count];
    return out;
}

inline std::uint64_t InstructionPointer(void* context) {
    if (context == nullptr) return 0;
    return static_cast<ucontext_t*>(context)->uc_mcontext->__ss.__pc;
}

inline char* AppendImage(char* out, char* end, std::uint64_t address) {
    Dl_info image{};
    if (address == 0 || dladdr(reinterpret_cast<void*>(address), &image) == 0 || image.dli_fname == nullptr) return Append(out, end, " (no image)");
    const char* name = std::strrchr(image.dli_fname, '/');
    out = Append(out, end, " (");
    out = Append(out, end, name != nullptr ? name + 1 : image.dli_fname);
    out = Append(out, end, "+");
    out = AppendHex(out, end, address - reinterpret_cast<std::uint64_t>(image.dli_fbase));
    if (image.dli_sname != nullptr) {
        out = Append(out, end, " ");
        out = Append(out, end, image.dli_sname);
    }
    return Append(out, end, ")");
}

inline void Send(const char* line, const char* end) {
    const auto written = ::write(logDescriptor.load(std::memory_order_relaxed), line, static_cast<std::size_t>(end - line));
    (void)written;
}

inline bool ReadMemory(std::uint64_t address, void* out, std::size_t bytes) {
    mach_vm_size_t read = 0;
    return mach_vm_read_overwrite(mach_task_self(), address, bytes, reinterpret_cast<mach_vm_address_t>(out), &read) == KERN_SUCCESS && read == bytes;
}

inline void WriteCallers(std::uint64_t link, std::uint64_t frame) {
    static constexpr unsigned MaximumCallers = 32;
    char line[640];
    char* const end = line + sizeof(line) - 1;
    std::uint64_t address = link;
    for (unsigned index = 0; index < MaximumCallers && address != 0; ++index) {
        char* out = Append(line, end, "[fatal] caller ");
        out = AppendDecimal(out, end, index);
        out = Append(out, end, ": ");
        out = AppendHex(out, end, address);
        out = AppendImage(out, end, address);
        *out++ = '\n';
        Send(line, out);
        std::uint64_t record[2];
        if (frame == 0 || (frame & 7u) != 0 || !ReadMemory(frame, record, sizeof(record)) || record[0] <= frame) return;
        frame = record[0];
        address = record[1];
    }
}

inline void WriteMemory(const char* name, std::uint64_t address) {
    static constexpr std::uint64_t Before = 64;
    std::uint64_t words[32];
    const std::uint64_t start = (address & ~std::uint64_t{7}) - Before;
    if (address < Before || !ReadMemory(start, words, sizeof(words))) return;
    char line[800];
    char* const end = line + sizeof(line) - 1;
    char* out = Append(line, end, "[fatal] memory at ");
    out = Append(out, end, name);
    out = Append(out, end, " from ");
    out = AppendHex(out, end, start);
    out = Append(out, end, ":");
    for (const auto word : words) {
        out = Append(out, end, " ");
        out = AppendHex(out, end, word);
    }
    *out++ = '\n';
    Send(line, out);
    static constexpr std::size_t Described = 64;
    if (const auto describe = describeWrites.load(std::memory_order_acquire); describe != nullptr) describe(address & ~std::uint64_t{7}, Described);
}

inline void WriteState(const __darwin_mcontext64& state) {
    static constexpr const char* names[] = {"x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "x18", "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28", "fp", "lr", "sp"};
    static constexpr std::size_t General = std::size(names) - 3u;
    std::uint64_t values[std::size(names)];
    for (std::size_t index = 0; index < General; ++index) values[index] = state.__ss.__x[index];
    values[General] = state.__ss.__fp;
    values[General + 1] = state.__ss.__lr;
    values[General + 2] = state.__ss.__sp;
    char thread[64]{};
    pthread_getname_np(pthread_self(), thread, sizeof(thread));
    char line[1024];
    char* const end = line + sizeof(line) - 1;
    char* out = Append(line, end, "[fatal] thread \"");
    out = Append(out, end, thread);
    out = Append(out, end, "\", registers");
    for (std::size_t index = 0; index < std::size(names); ++index) {
        out = Append(out, end, " ");
        out = Append(out, end, names[index]);
        out = Append(out, end, "=");
        out = AppendHex(out, end, values[index]);
    }
    *out++ = '\n';
    Send(line, out);
    WriteCallers(state.__ss.__lr, state.__ss.__fp);
    for (std::size_t index = 0; index < std::size(names); ++index) WriteMemory(names[index], values[index]);
}

inline void Write(int signal, const siginfo_t* info, void* context) {
    char line[640];
    char* const end = line + sizeof(line) - 1;
    char* out = Append(line, end, "[fatal] host signal ");
    out = AppendDecimal(out, end, static_cast<unsigned>(signal));
    out = Append(out, end, signal == SIGSEGV ? " (SIGSEGV)" : signal == SIGBUS ? " (SIGBUS)" : signal == SIGILL ? " (SIGILL)" : signal == SIGABRT ? " (SIGABRT)" : signal == SIGTRAP ? " (SIGTRAP)" : "");
    out = Append(out, end, " that no handler takes ends the game: address ");
    out = AppendHex(out, end, info != nullptr ? reinterpret_cast<std::uint64_t>(info->si_addr) : 0);
    const std::uint64_t instruction = InstructionPointer(context);
    out = Append(out, end, ", instruction ");
    out = AppendHex(out, end, instruction);
    out = AppendImage(out, end, instruction);
    *out++ = '\n';
    Send(line, out);
    if (context != nullptr) WriteState(*static_cast<ucontext_t*>(context)->uc_mcontext);
}

}
