#include "prx/libc/include/Api.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "prx/libc/include/General.hpp"

#include <dlfcn.h>
#include <execinfo.h>

namespace {

constexpr int MaxFrames = 256;
constexpr std::size_t NameOffset = 0x10;
constexpr char GuestSuffix[] = ".guest.prx";

struct Frame {
    std::uint32_t offset;
    std::string module;
};

struct FrameRecord {
    FrameRecord* next;
    std::uint32_t offset;
    std::uint32_t reserved;
};
static_assert(sizeof(FrameRecord) == NameOffset);

[[gnu::noinline]] std::vector<Frame> CaptureFrames(int limit, const void* caller) {
    void* addresses[MaxFrames];
    const int captured = backtrace(addresses, MaxFrames);
    std::vector<Frame> frames;
    int first = 2;
    for (int index = 0; index < captured; ++index) {
        if (addresses[index] != caller) continue;
        first = index;
        break;
    }
    for (int index = first; index < captured && (limit < 0 || static_cast<int>(frames.size()) < limit); ++index) {
        Dl_info info{};
        if (dladdr(addresses[index], &info) == 0 || info.dli_fbase == nullptr || info.dli_fname == nullptr) continue;
        const auto offset = reinterpret_cast<std::uintptr_t>(addresses[index]) - reinterpret_cast<std::uintptr_t>(info.dli_fbase);
        if (offset > UINT32_MAX) continue;
        std::string module = info.dli_fname;
        if (const auto slash = module.find_last_of("/\\"); slash != std::string::npos) module.erase(0, slash + 1);
        if (module.size() > sizeof(GuestSuffix) - 1 && module.compare(module.size() - (sizeof(GuestSuffix) - 1), std::string::npos, GuestSuffix) == 0)
            module.resize(module.size() - (sizeof(GuestSuffix) - 1));
        frames.push_back({static_cast<std::uint32_t>(offset), std::move(module)});
    }
    return frames;
}

std::size_t RecordSize(const Frame& frame) {
    return (NameOffset + frame.module.size() + 1 + 7) & ~std::size_t{7};
}

void WriteBacktraceOutput(void* destination, const void* source, std::size_t bytes, const char* function) {
    if (!GuestCopyOut_nid_no_patch(destination, source, bytes))
        throw std::invalid_argument(std::string(function) + ": unwritable output");
}

void WriteAtomicOutputs(
    int* count,
    int countValue,
    void* secondDestination,
    const void* secondSource,
    std::size_t secondBytes,
    const char* function
) {
    int originalCount = 0;
    const bool hadCount = GuestCopyIn_nid_no_patch(&originalCount, count, sizeof(originalCount));
    WriteBacktraceOutput(count, &countValue, sizeof(countValue), function);
    if (secondBytes != 0 && !GuestCopyOut_nid_no_patch(secondDestination, secondSource, secondBytes)) {
        if (hadCount) GuestCopyOut_nid_no_patch(count, &originalCount, sizeof(originalCount));
        throw std::invalid_argument(std::string(function) + ": unwritable output");
    }
}

}  // namespace

extern "C" {

int APS5_VABI sceLibcBacktraceGetBufferSize_nid_postfix(int limit, int* count, std::size_t* size) {
    if (count == nullptr || size == nullptr) return 1;
    const auto frames = CaptureFrames(limit, __builtin_return_address(0));
    std::size_t total = 0;
    for (const auto& frame : frames) total += RecordSize(frame);
    const int frameCount = static_cast<int>(frames.size());
    WriteAtomicOutputs(count, frameCount, size, &total, sizeof(total), __func__);
    return 0;
}

int APS5_VABI sceLibcBacktraceSelf_nid_postfix(int limit, void* buffer, std::size_t size, int* count) {
    if (buffer == nullptr || count == nullptr) return 1;
    const auto frames = CaptureFrames(limit, __builtin_return_address(0));
    const auto base = reinterpret_cast<std::uintptr_t>(buffer);
    std::size_t used = 0;
    bool hasPrevious = false;
    std::size_t previousOffset = 0;
    int written = 0;
    std::vector<unsigned char> staged;
    for (const auto& frame : frames) {
        const auto bytes = RecordSize(frame);
        if (bytes > size - used) break;
        if (used > UINTPTR_MAX - base || bytes > UINTPTR_MAX - base - used)
            throw std::invalid_argument("sceLibcBacktraceSelf: output range wraps");
        auto* record = reinterpret_cast<FrameRecord*>(base + used);
        const FrameRecord value{nullptr, frame.offset, 0};
        staged.resize(used + bytes, 0);
        std::memcpy(staged.data() + used, &value, sizeof(value));
        if (!frame.module.empty())
            std::memcpy(staged.data() + used + NameOffset, frame.module.data(), frame.module.size());
        if (hasPrevious) std::memcpy(staged.data() + previousOffset, &record, sizeof(record));
        hasPrevious = true;
        previousOffset = used;
        used += bytes;
        ++written;
    }
    WriteAtomicOutputs(count, written, buffer, staged.data(), staged.size(), __func__);
    return 0;
}

}
