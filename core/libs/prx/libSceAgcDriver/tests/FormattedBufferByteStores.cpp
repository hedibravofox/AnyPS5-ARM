#include "BdaAbi.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <array>
#include <cstdio>
#include <exception>
#include <span>
#include <spirv/unified1/spirv.hpp>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ShaderRecompiler;

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

SpirvTarget Target(bool byteAccess) {
    static constexpr std::array<std::uint32_t, 3> withBytes{
        spv::CapabilityInt64, spv::CapabilityPhysicalStorageBufferAddresses, spv::CapabilityStorageBuffer8BitAccess,
    };
    static constexpr std::array<std::uint32_t, 2> withoutBytes{spv::CapabilityInt64, spv::CapabilityPhysicalStorageBufferAddresses};
    static constexpr std::array<std::string_view, 4> extensions{
        "SPV_EXT_descriptor_indexing", "SPV_KHR_8bit_storage", "SPV_KHR_float_controls", "SPV_KHR_physical_storage_buffer",
    };
    return {0x00401000u, 0x00010300u, 32, BdaAbi::Version, byteAccess ? std::span<const std::uint32_t>(withBytes) : std::span<const std::uint32_t>(withoutBytes), extensions, false,
            {1024, 1024, 64}, 1024, 32768, {}, {}};
}

struct Counts {
    std::size_t compareExchanges = 0;
    std::size_t byteStores = 0;
    std::size_t byteTypes = 0;
    bool byteCapability = false;
    bool byteBuffers = false;
};

Counts Count(std::span<const std::uint32_t> words) {
    Check(words.size() >= 5 && words[0] == spv::MagicNumber, "formatted buffer byte stores: missing SPIR-V module");
    Counts counts;
    std::uint32_t byteType = 0;
    std::vector<std::uint32_t> bytePointers;
    for (std::size_t offset = 5; offset < words.size();) {
        const auto count = words[offset] >> spv::WordCountShift;
        Check(count != 0 && count <= words.size() - offset, "formatted buffer byte stores: malformed SPIR-V instruction");
        const auto opcode = words[offset] & spv::OpCodeMask;
        if (opcode == spv::OpAtomicCompareExchange) ++counts.compareExchanges;
        if (opcode == spv::OpCapability && words[offset + 1] == spv::CapabilityStorageBuffer8BitAccess) counts.byteCapability = true;
        if (opcode == spv::OpTypeInt && words[offset + 2] == 8u) {
            ++counts.byteTypes;
            byteType = words[offset + 1];
        }
        if (opcode == spv::OpTypePointer && words[offset + 2] == spv::StorageClassStorageBuffer && words[offset + 3] == byteType && byteType != 0) bytePointers.push_back(words[offset + 1]);
        if (opcode == spv::OpName) {
            const auto name = std::string_view(reinterpret_cast<const char*>(&words[offset + 2]));
            if (name == "buffers_u8") counts.byteBuffers = true;
        }
        offset += count;
    }
    std::vector<std::uint32_t> byteChains;
    for (std::size_t offset = 5; offset < words.size();) {
        const auto count = words[offset] >> spv::WordCountShift;
        const auto opcode = words[offset] & spv::OpCodeMask;
        if (opcode == spv::OpAccessChain) {
            for (const auto pointer : bytePointers) {
                if (words[offset + 1] == pointer) byteChains.push_back(words[offset + 2]);
            }
        }
        if (opcode == spv::OpStore) {
            for (const auto chain : byteChains) {
                if (words[offset + 1] == chain) ++counts.byteStores;
            }
        }
        offset += count;
    }
    return counts;
}

RecompileResult Compile(bool byteAccess, bool vertex = false) {
    std::vector<std::uint32_t> code{0xe0000000u, 0x80020a00u, 0xbf8c3f70u, 0xe0100000u, 0x80020a00u};
    if (vertex) code.insert(code.end(), {0xf80008cfu, 0x03020100u});
    code.push_back(0xbf810000u);
    const std::span<const std::uint32_t> words(code);
    const std::array<MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(words)}}};
    const std::array<std::uint32_t, 12> userData{0u, 0u, 0u, 0u, 0x10000000u, 0u, 0x1000u, 0x31016facu, 0x20000000u, 0u, 0x1000u, 0x31038facu};
    RecompileRequest request{};
    request.shader = {vertex ? ShaderStage::Vertex : ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), words, 0, {}};
    request.target = Target(byteAccess);
    request.layout = {0, 0, 0, 128};
    request.context.waveSize = 32;
    request.context.userDataBaseRegister = 0;
    request.context.userData = userData;
    if (vertex) request.context.vertex = ShaderVertexStageInfo{};
    else request.context.compute = ShaderComputeStageInfo{{32u, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    request.context.memory = memory;
    request.target.mslModules = true;
    request.useCache = false;
    return Recompile(request);
}

std::string WriteFunction(const std::string& source) {
    const auto begin = source.find("static inline void aps5_write_bits(");
    Check(begin != std::string::npos, "formatted buffer byte stores: the Metal text has no sub-dword store function");
    const auto branch = source.find("if (byteStores) {", begin);
    const auto end = source.find("\n    }\n", branch);
    Check(branch != std::string::npos && end != std::string::npos, "formatted buffer byte stores: the Metal store function has no byte branch");
    return source.substr(branch, end - branch);
}

void CheckMetal(const RecompileResult& bytes, const RecompileResult& dwords) {
    const std::string name = "formatted buffer byte stores";
    const auto source = MslSource(bytes, name);
    const auto stores = [](const std::string& flag) {
        return [=](const std::string& text) {
            const auto matching = CountText(text, "u, " + flag + ");");
            return CountText(text, "aps5_write_bits(") >= 4 && CountText(text, "aps5_write_bits(") == matching && CountText(text, "aps5_update(") == 0;
        };
    };
    const auto text = MslMain(source, name);
    RequireMslText(text, ReplaceText(text, "8u, true);", "8u, false);"), name + ": the 8-bit components are not stored as bytes in the Metal text", stores("true"));
    const auto branch = WriteFunction(source);
    RequireMslText(branch, ReplaceText(branch, "[first + byte] = stored;", "; aps5_update(b.data + index, 0xffu, stored);"), name + ": the Metal byte store still patches the dword", [](const std::string& body) {
        return CountText(body, "[first + byte] = stored;") == 2 && CountText(body, "device uchar*") != 0 && CountText(body, "aps5_update(") == 0 && CountText(body, "atomic") == 0;
    });
    const auto patched = MslMain(MslSource(dwords, name), name);
    RequireMslText(patched, ReplaceText(patched, "8u, false);", "8u, true);"), name + ": without StorageBuffer8BitAccess the Metal stores do not fall back to the dword patch", stores("false"));
}

}

int main() {
    try {
        const auto byteResult = Compile(true);
        const auto bytes = Count(byteResult.spirv.Words());
        Check(bytes.compareExchanges == 0, "formatted buffer byte stores: a store still patches its dword with " + std::to_string(bytes.compareExchanges) + " compare-exchange loops");
        Check(bytes.byteBuffers && bytes.byteCapability && bytes.byteTypes == 1, "formatted buffer byte stores: the byte view of the buffers is not declared under StorageBuffer8BitAccess");
        Check(bytes.byteStores >= 4, "formatted buffer byte stores: the 8-bit components are stored with " + std::to_string(bytes.byteStores) + " byte stores, expected at least 4");
        const auto dwordResult = Compile(false);
        const auto dwords = Count(dwordResult.spirv.Words());
        Check(dwords.compareExchanges > 0 && !dwords.byteBuffers && !dwords.byteCapability, "formatted buffer byte stores: without StorageBuffer8BitAccess the stores do not fall back to the dword patch");
        CheckMetal(byteResult, dwordResult);
        std::printf("formatted buffer byte stores tests passed (%zu byte stores, %zu compare-exchange loops without the capability)\n", bytes.byteStores, dwords.compareExchanges);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
