#include "prx/libSceAgcDriver/Graphics/include/EmptySlots.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <tuple>

namespace AgcDriver::Graphics {

namespace {

using SlotKey = std::tuple<EmptySlotKind, std::string, std::string, std::uint64_t, std::uint64_t, std::uint32_t, std::uint32_t>;

struct SlotCounts {
    std::mutex mutex;
    std::map<SlotKey, std::uint64_t> seen;
};

SlotCounts& Counts() {
    static auto* counts = new SlotCounts;
    return *counts;
}

const char* KindName(EmptySlotKind kind) {
    switch (kind) {
    case EmptySlotKind::Missing: return "missing";
    case EmptySlotKind::Empty: return "empty";
    case EmptySlotKind::Lost: return "lost";
    }
    return "unknown";
}

}

bool LogsEmptySlots() {
    static const bool enabled = [] {
        const char* text = std::getenv("APS5_LOG_EMPTY_SLOTS");
        const bool on = text != nullptr && *text != '\0' && std::string_view(text) != "0";
        if (on) {
            std::fprintf(stderr, "[empty-slot] on: missing = the text reads a slot its list lacks, empty = the guest descriptor is empty, lost = the guest describes a buffer that is not bound\n");
            std::atexit([] { std::fprintf(stderr, "[empty-slot] at exit: %s\n", EmptySlotSummary().c_str()); });
        }
        return on;
    }();
    return enabled;
}

void NoteEmptySlot(const EmptySlot& slot, std::span<const std::uint32_t> words) {
    auto& counts = Counts();
    std::uint64_t count = 0;
    {
        std::lock_guard lock(counts.mutex);
        count = ++counts.seen[{slot.kind, slot.stage, slot.resource, slot.spirv, slot.msl, slot.binding, slot.element}];
    }
    if (!std::has_single_bit(count)) return;
    std::string text;
    for (const auto word : words) {
        std::array<char, 16> part{};
        std::snprintf(part.data(), part.size(), " %08x", static_cast<unsigned>(word));
        text += part.data();
    }
    std::fprintf(stderr, "[empty-slot] %s: %s program spirv %016llx msl %016llx, %s binding %u element %u, count %llu, words%s\n", KindName(slot.kind), slot.stage, static_cast<unsigned long long>(slot.spirv), static_cast<unsigned long long>(slot.msl), slot.resource,
                 static_cast<unsigned>(slot.binding), static_cast<unsigned>(slot.element), static_cast<unsigned long long>(count), text.empty() ? " none" : text.c_str());
}

std::string EmptySlotSummary() {
    auto& counts = Counts();
    std::array<std::uint64_t, 3> slots{};
    std::array<std::uint64_t, 3> uses{};
    {
        std::lock_guard lock(counts.mutex);
        for (const auto& [key, count] : counts.seen) {
            const auto kind = static_cast<std::size_t>(std::get<0>(key));
            ++slots.at(kind);
            uses.at(kind) += count;
        }
    }
    std::string text;
    for (std::size_t kind = 0; kind < slots.size(); ++kind) text += (kind == 0 ? "" : ", ") + std::string(KindName(static_cast<EmptySlotKind>(kind))) + " " + std::to_string(slots[kind]) + " slots in " + std::to_string(uses[kind]) + " uses";
    return text;
}

std::vector<std::uint32_t> MissingSlotBindings(std::string_view compilerMessage) {
    constexpr std::string_view prefix = "aps5_missing_slot_0_";
    std::vector<std::uint32_t> bindings;
    for (auto at = compilerMessage.find(prefix); at != std::string_view::npos; at = compilerMessage.find(prefix, at)) {
        at += prefix.size();
        std::uint32_t binding = 0;
        const auto parsed = std::from_chars(compilerMessage.data() + at, compilerMessage.data() + compilerMessage.size(), binding);
        if (parsed.ec == std::errc{} && std::ranges::find(bindings, binding) == bindings.end()) bindings.push_back(binding);
    }
    return bindings;
}

}
