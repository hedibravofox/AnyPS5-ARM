#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_EMPTYSLOTS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_EMPTYSLOTS_HPP

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver::Graphics {

enum class EmptySlotKind : std::uint32_t { Missing, Empty, Lost };

struct EmptySlot {
    EmptySlotKind kind;
    const char* stage;
    const char* resource;
    std::uint64_t spirv;
    std::uint64_t msl;
    std::uint32_t binding;
    std::uint32_t element;
};

[[nodiscard]] bool LogsEmptySlots();
void NoteEmptySlot(const EmptySlot& slot, std::span<const std::uint32_t> words);
[[nodiscard]] std::string EmptySlotSummary();
[[nodiscard]] std::vector<std::uint32_t> MissingSlotBindings(std::string_view compilerMessage);

}

#endif
