#include "LifterImpl.hpp"

#include <algorithm>
#include <cstring>
#include <optional>
#include <vector>

namespace Translator {

namespace {

constexpr std::size_t MinRoutines = 16;
constexpr std::uint64_t RoutineAlignment = 32;
constexpr std::uint8_t Padding = 0xcc;

struct Routine {
    std::uint32_t codeOffset;
    std::uint32_t codeSize;
    std::uint32_t metadataOffset;
    std::uint32_t metadataSize;
};
static_assert(sizeof(Routine) == 16);

bool Follows(const Routine& previous, const Routine& next) {
    const auto end = std::uint64_t{previous.codeOffset} + previous.codeSize;
    const auto metadataEnd = std::uint64_t{previous.metadataOffset} + previous.metadataSize;
    return previous.codeSize != 0 && next.codeSize != 0 && next.codeOffset % RoutineAlignment == 0 && next.codeOffset >= end && next.codeOffset - end <= 2 * RoutineAlignment &&
           next.metadataOffset >= metadataEnd && next.metadataOffset - metadataEnd <= 2 * RoutineAlignment;
}

std::vector<Routine> TableAt(const std::uint8_t* bytes, std::uint64_t size) {
    std::vector<Routine> table;
    for (Routine next; size >= sizeof(next); bytes += sizeof(next), size -= sizeof(next)) {
        std::memcpy(&next, bytes, sizeof(next));
        if (table.empty() ? next.codeOffset != 0 || next.metadataOffset != 0 || next.codeSize == 0 : !Follows(table.back(), next)) break;
        table.push_back(next);
    }
    return table;
}

bool Holds(const std::uint8_t* code, const std::vector<Routine>& table) {
    for (std::size_t index = 0; index + 1 < table.size(); ++index) {
        const auto* gap = code + table[index].codeOffset + table[index].codeSize;
        if (!std::all_of(gap, code + table[index + 1].codeOffset, [](std::uint8_t byte) { return byte == Padding; })) return false;
    }
    const auto empty = std::count_if(table.begin(), table.end(), [&](const Routine& entry) { return code[entry.codeOffset] == Padding; });
    return static_cast<std::size_t>(empty) < table.size() / 2;
}

}

void Lifter::Impl::AddRoutines() {
    for (const auto& data : elf.Loads()) {
        if (data.Writable() || data.Executable()) continue;
        const auto* bytes = elf.At(data.vaddr, data.fileSize);
        if (bytes == nullptr) continue;
        for (std::uint64_t at = 0; at + sizeof(Routine) <= data.fileSize;) {
            const auto table = TableAt(bytes + at, data.fileSize - at);
            std::uint64_t padding = 0;
            for (std::size_t index = 0; index + 1 < table.size(); ++index) padding += table[index + 1].codeOffset - table[index].codeOffset - table[index].codeSize;
            if (table.size() < MinRoutines || padding < MinRoutines) {
                at += 4;
                continue;
            }
            const auto codeSize = std::uint64_t{table.back().codeOffset} + table.back().codeSize;
            std::vector<std::uint64_t> bases;
            for (const auto& code : elf.Loads()) {
                const auto* text = code.Executable() ? elf.At(code.vaddr, code.fileSize) : nullptr;
                if (text == nullptr) continue;
                const auto first = (RoutineAlignment - code.vaddr % RoutineAlignment) % RoutineAlignment;
                for (auto offset = first; offset + codeSize <= code.fileSize; offset += RoutineAlignment) {
                    if (Holds(text + offset, table)) bases.push_back(code.vaddr + offset);
                }
            }
            if (bases.size() != 1) {
                at += 4;
                continue;
            }
            for (const auto& entry : table) routines[bases.front() + entry.codeOffset] = bases.front() + entry.codeOffset + entry.codeSize;
            at += table.size() * sizeof(Routine);
        }
    }
}

}
