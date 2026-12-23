#ifndef CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLSLOTUSES_HPP
#define CORE_SHADER_RECOMPILIER_MSLBACKEND_INCLUDE_MSLBACKEND_MSLSLOTUSES_HPP

#include <compare>
#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

namespace ShaderRecompiler {

enum class MslFixedTest : std::uint32_t { Equal, NotEqual, Below, AtLeast };

struct MslFixedCondition {
    std::uint32_t id = 0;
    MslFixedTest test = MslFixedTest::Equal;
    std::uint32_t value = 0;
    auto operator<=>(const MslFixedCondition&) const = default;
};

inline constexpr std::uint32_t MslPushDataUse = 0xffffffffu;

struct MslSlotUse {
    std::uint32_t binding = 0;
    bool uncertain = false;
    std::vector<MslFixedCondition> conditions;
    auto operator<=>(const MslSlotUse&) const = default;
};

struct MslSlotUses {
    std::vector<MslSlotUse> uses;
    std::map<std::uint32_t, std::uint32_t> defaults;
    bool operator==(const MslSlotUses&) const = default;
};

struct MslReachedSlots {
    std::vector<std::uint32_t> bindings;
    std::vector<std::uint32_t> uncertain;
    bool readsPushData = false;
    bool operator==(const MslReachedSlots&) const = default;
};

MslSlotUses CollectMslSlotUses(std::string_view source);
MslReachedSlots ReachedMslSlots(const MslSlotUses& uses, const std::map<std::uint32_t, std::uint32_t>& values);

}

#endif
