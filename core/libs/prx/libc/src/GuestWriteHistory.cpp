#include "prx/libc/include/GuestWriteHistory.hpp"
#include "prx/libc/include/FatalLine.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mach/mach_time.h>
#include <memory>
#include <stdexcept>
#include <string>

namespace GuestWriteHistory {
namespace {

constexpr std::size_t Callers = 6;
constexpr std::size_t MaximumEntries = std::size_t{1} << 22u;
constexpr unsigned MaximumDescribed = 12;

struct Entry {
    std::atomic<std::uint64_t> sequence{0};
    std::atomic<std::uint64_t> begin{0};
    std::atomic<std::uint64_t> bytes{0};
    std::atomic<std::uint64_t> time{0};
    std::atomic<std::uint32_t> kind{0};
    std::atomic<std::int64_t> word{UnknownValue};
    std::array<std::atomic<std::uint64_t>, Callers> callers{};
};

struct History {
    std::size_t count = 0;
    std::unique_ptr<Entry[]> entries;
    std::atomic<std::uint64_t> next{0};

    History() {
        const char* const text = std::getenv("APS5_GUEST_WRITE_HISTORY");
        if (text == nullptr) return;
        std::size_t wanted = 0;
        const char* const end = text + std::strlen(text);
        const auto parsed = std::from_chars(text, end, wanted);
        if (parsed.ec != std::errc{} || parsed.ptr != end || wanted > MaximumEntries) throw std::runtime_error("APS5_GUEST_WRITE_HISTORY takes 0 to " + std::to_string(MaximumEntries) + " entries");
        if (wanted == 0) return;
        count = std::bit_ceil(wanted);
        entries = std::make_unique<Entry[]>(count);
        FatalLine::describeWrites.store(&GuestWriteHistoryDescribe_nid_no_patch, std::memory_order_release);
    }
};

History& Get() {
    static History& history = *new History();
    return history;
}

const char* Name(std::uint32_t kind) {
    switch (static_cast<Kind>(kind)) {
        case Kind::Library: return "library store";
        case Kind::DriverStore: return "driver store";
        case Kind::GpuWrite: return "GPU write";
        case Kind::GpuPossibleWrite: return "possible GPU write";
        case Kind::GpuRecorded: return "recorded GPU write";
        case Kind::GpuLabel: return "recorded GPU label";
    }
    return "unknown write";
}

void Send(const Entry& entry, std::uint64_t begin, std::uint64_t bytes, std::uint64_t time) {
    mach_timebase_info_data_t base{};
    mach_timebase_info(&base);
    const auto age = (mach_absolute_time() - time) * base.numer / base.denom / 1000u;
    char line[1600];
    char* const end = line + sizeof(line) - 1;
    char* out = FatalLine::Append(line, end, "[fatal] ");
    out = FatalLine::Append(out, end, Name(entry.kind.load(std::memory_order_relaxed)));
    out = FatalLine::Append(out, end, " ");
    out = FatalLine::AppendHex(out, end, begin);
    out = FatalLine::Append(out, end, "+");
    out = FatalLine::AppendHex(out, end, bytes);
    if (const auto word = entry.word.load(std::memory_order_relaxed); word != UnknownValue) {
        out = FatalLine::Append(out, end, " of ");
        out = FatalLine::AppendHex(out, end, static_cast<std::uint64_t>(word));
    }
    out = FatalLine::Append(out, end, ", ");
    out = FatalLine::AppendDecimal(out, end, static_cast<unsigned>(std::min<std::uint64_t>(age, std::numeric_limits<unsigned>::max())));
    out = FatalLine::Append(out, end, " us ago, from");
    for (const auto& caller : entry.callers) {
        const auto address = caller.load(std::memory_order_relaxed);
        if (address == 0) break;
        out = FatalLine::Append(out, end, " ");
        out = FatalLine::AppendHex(out, end, address);
        out = FatalLine::AppendImage(out, end, address);
    }
    *out++ = '\n';
    FatalLine::Send(line, out);
}

}

extern "C" {

bool GuestWriteHistoryEnabled_nid_no_patch() {
    return Get().count != 0;
}

void GuestWriteHistoryAdd_nid_no_patch(std::uintptr_t begin, std::size_t bytes, Kind kind, std::int64_t word) {
    auto& history = Get();
    if (history.count == 0 || bytes == 0) return;
    const auto index = history.next.fetch_add(1, std::memory_order_relaxed);
    auto& entry = history.entries[index & (history.count - 1u)];
    entry.sequence.store(0, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    entry.begin.store(begin, std::memory_order_relaxed);
    entry.bytes.store(bytes, std::memory_order_relaxed);
    entry.time.store(mach_absolute_time(), std::memory_order_relaxed);
    entry.kind.store(static_cast<std::uint32_t>(kind), std::memory_order_relaxed);
    entry.word.store(word, std::memory_order_relaxed);
    auto frame = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    for (auto& caller : entry.callers) {
        std::uintptr_t record[2]{};
        if (frame != 0) std::memcpy(record, reinterpret_cast<const void*>(frame), sizeof(record));
        caller.store(record[1], std::memory_order_relaxed);
        frame = record[0] > frame && (record[0] & 7u) == 0 ? record[0] : 0;
    }
    entry.sequence.store(index + 1u, std::memory_order_release);
}

void GuestWriteHistoryDescribe_nid_no_patch(std::uintptr_t begin, std::size_t bytes) {
    auto& history = Get();
    const auto next = history.next.load(std::memory_order_acquire);
    const auto kept = std::min<std::uint64_t>(next, history.count);
    unsigned described = 0;
    for (std::uint64_t back = 0; back < kept && described < MaximumDescribed; ++back) {
        const auto index = next - 1u - back;
        const auto& entry = history.entries[index & (history.count - 1u)];
        if (entry.sequence.load(std::memory_order_acquire) != index + 1u) continue;
        const auto first = entry.begin.load(std::memory_order_relaxed);
        const auto length = entry.bytes.load(std::memory_order_relaxed);
        const auto time = entry.time.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (entry.sequence.load(std::memory_order_relaxed) != index + 1u) continue;
        if (first >= begin + bytes || first + length <= begin) continue;
        Send(entry, first, length, time);
        ++described;
    }
}

}

}
