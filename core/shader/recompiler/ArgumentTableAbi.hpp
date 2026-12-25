#ifndef CORE_SHADER_RECOMPILER_ARGUMENTTABLEABI_HPP
#define CORE_SHADER_RECOMPILER_ARGUMENTTABLEABI_HPP

#include "RuntimeAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ShaderRecompiler::ArgumentTableAbi {

enum class Head : std::uint32_t {
    Gds,
    BdaPagetable,
    FaultBuffer,
    FlattenedSrt,
    ShaderData,
    ImageTableMap,
    SamplerTable,
    ImageTable,
    ImageStorageTable,
    WorkgroupMemory,
    SplitState,
    Count
};

struct AddressEntry {
    std::uint64_t address = 0;
    std::uint64_t bytes = 0;
};

inline constexpr std::uint32_t BufferIndex = 0u;
inline constexpr std::uint32_t MeshRecordsBufferIndex = 2u;
inline constexpr std::uint32_t MeshRecordsSlots = 3u;
inline constexpr std::uint32_t AddressBytes = sizeof(AddressEntry);
inline constexpr std::uint32_t HandleBytes = 8u;
inline constexpr std::uint32_t SlotBytes = 8u;
inline constexpr std::uint32_t HeadBytes = static_cast<std::uint32_t>(Head::Count) * AddressBytes;
inline constexpr std::uint32_t MaxBytes = HeadBytes + RuntimeAbi::BufferCapacity * AddressBytes
    + (RuntimeAbi::FirstStorageImageBinding - RuntimeAbi::FirstImageBinding) * RuntimeAbi::SampledHeapCapacity * HandleBytes
    + (static_cast<std::uint32_t>(RuntimeAbi::Binding::Samplers) - RuntimeAbi::FirstStorageImageBinding) * RuntimeAbi::StorageHeapCapacity * HandleBytes
    + RuntimeAbi::SamplerHeapCapacity * HandleBytes;

struct KindRange {
    std::uint32_t binding = 0;
    std::uint32_t offset = 0;
    std::uint32_t count = 0;
    bool operator==(const KindRange&) const = default;
};

struct Layout {
    std::uint32_t bytes = HeadBytes;
    std::vector<KindRange> kinds;
    bool operator==(const Layout&) const = default;
};

inline constexpr std::uint32_t HeadOffset(Head head) {
    return static_cast<std::uint32_t>(head) * AddressBytes;
}

inline constexpr std::optional<Head> HeadOf(RuntimeAbi::Binding kind) {
    switch (kind) {
    case RuntimeAbi::Binding::Gds: return Head::Gds;
    case RuntimeAbi::Binding::BdaPagetable: return Head::BdaPagetable;
    case RuntimeAbi::Binding::FaultBuffer: return Head::FaultBuffer;
    case RuntimeAbi::Binding::FlattenedSrt: return Head::FlattenedSrt;
    case RuntimeAbi::Binding::ShaderData: return Head::ShaderData;
    case RuntimeAbi::Binding::ImageTableMap: return Head::ImageTableMap;
    case RuntimeAbi::Binding::SamplerTable: return Head::SamplerTable;
    case RuntimeAbi::Binding::ImageTable: return Head::ImageTable;
    case RuntimeAbi::Binding::ImageStorageTable: return Head::ImageStorageTable;
    default: return std::nullopt;
    }
}

static_assert(sizeof(AddressEntry) == 16u && offsetof(AddressEntry, bytes) == 8u);
static_assert(HeadBytes == 176u && MaxBytes == 31408u && MaxBytes <= 65536u);
static_assert(RuntimeAbi::SampledHeapCapacity <= 64u && RuntimeAbi::StorageHeapCapacity <= 64u && RuntimeAbi::SamplerHeapCapacity <= 64u);

}

#endif
