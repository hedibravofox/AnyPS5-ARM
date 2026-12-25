#include "DeviceFeature.hpp"
#include "BdaShader.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace ShaderRecompiler;

constexpr std::uint32_t CoherentBit = 0x00010000u;
constexpr std::uint32_t WaitForLoads = 0xbf8c3f70u;
constexpr std::uint32_t EndProgram = 0xbf810000u;
constexpr std::uint32_t ZeroAddress = 0x7e020280u;
constexpr std::uint32_t OneInV3 = 0x7e060281u;

struct UserData {
    std::uint64_t address = 0;
    std::uint64_t second = 0;
    std::array<std::uint32_t, 4> values{};
    std::uint32_t outputBytes = BdaTestOutputBytes;
};

std::uint32_t LoadOpcode(std::uint32_t bits, std::uint32_t dwords) {
    if (bits == 8u) return 8u;
    if (bits == 16u) return 10u;
    return dwords == 1u ? 12u : dwords == 2u ? 13u : dwords == 3u ? 15u : 14u;
}

std::uint32_t StoreOpcode(std::uint32_t bits, std::uint32_t dwords) {
    return bits == 8u ? 24u : bits == 16u ? 26u : LoadOpcode(32u, dwords) + 16u;
}

std::uint32_t GlobalAccess(std::uint32_t opcode, std::int32_t offset, bool coherent) {
    if (offset < -2048 || offset > 2047) throw std::runtime_error("a global access offset does not fit its instruction");
    return 0xdc008000u | (opcode << 18u) | (coherent ? CoherentBit : 0u) | (static_cast<std::uint32_t>(offset) & 0xfffu);
}

std::uint32_t MoveScalar(std::uint32_t vector, std::uint32_t scalar) { return 0x7e000200u | (vector << 17u) | scalar; }

void StoreOutput(std::vector<std::uint32_t>& code, std::uint32_t word, std::uint32_t vector) {
    code.insert(code.end(), {0xe0700000u | word * 4u, 0x80010000u | (vector << 8u)});
}

RecompileResult Compile(std::span<const std::uint32_t> code, const UserData& data, std::uint32_t lanes) {
    static constexpr std::array<std::uint32_t, 7> capabilities{
        ShaderRecompiler::DeviceFeature::Shader, ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::GroupNonUniform, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess,
        ShaderRecompiler::DeviceFeature::GroupNonUniformBallot, ShaderRecompiler::DeviceFeature::GroupNonUniformShuffle,
    };
    static constexpr std::array<std::string_view, 3> extensions{"SPV_KHR_storage_buffer_storage_class", "SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    const auto low = [](std::uint64_t value) { return static_cast<std::uint32_t>(value); };
    const auto high = [](std::uint64_t value) { return static_cast<std::uint32_t>(value >> 32u); };
    const std::array<std::uint32_t, 16> userData{low(data.address), high(data.address), low(data.second), high(data.second), 0x1000u, 0u, data.outputBytes, 0x31016facu,
        data.values[0], data.values[1], data.values[2], data.values[3], 0u, 0u, 0x1000u, 0x31016facu};
    RecompileRequest request{};
    request.shader = {ShaderStage::Compute, 0x20000u, code, 0, {}};
    request.context.waveSize = 32u;
    request.context.userData = userData;
    request.context.compute = ShaderComputeStageInfo{{lanes, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32;
    request.target.bdaAbiVersion = BdaAbi::Version;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024;
    request.target.maxWorkgroupSharedMemoryBytes = 32768;
    request.target.coherentBufferAtomics = true;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    return Recompile(request);
}

BdaTestShader Make(std::span<const std::uint32_t> code, std::size_t access, const UserData& data, std::uint32_t lanes = 1) {
    const auto result = Compile(code, data, lanes);
    if (result.msl.empty()) throw std::runtime_error("a guest address test program has no Metal text: " + result.mslRefusal);
    for (const auto& binding : result.bindings) {
        const bool expected = binding.role == DescriptorRole::GuestBuffers || binding.role == DescriptorRole::BdaPagetable || binding.role == DescriptorRole::FaultBuffer;
        if (!expected || binding.count != 1u) throw std::runtime_error("a guest address test program binds more than its table, its fault buffer and its output");
    }
    const auto words = result.msl.Words();
    return {{words.begin(), words.end()}, result.pushConstants, static_cast<std::uint32_t>(access * sizeof(std::uint32_t))};
}

}

BdaTestShader MakeBdaReadTestShader(std::uint64_t address, std::uint32_t bits, std::int32_t offset, bool coherent) {
    std::vector<std::uint32_t> code{ZeroAddress, GlobalAccess(LoadOpcode(bits, 1u), offset, coherent), 0x04000001u, WaitForLoads};
    StoreOutput(code, 0u, 4u);
    code.push_back(EndProgram);
    return Make(code, 1u, {.address = address});
}

BdaTestShader MakeBdaSpanReadTestShader(std::uint64_t address, std::int32_t offset, std::uint32_t dwords, std::uint32_t used, bool coherent) {
    std::vector<std::uint32_t> code{ZeroAddress, GlobalAccess(LoadOpcode(32u, dwords), offset, coherent), 0x04000001u, WaitForLoads};
    for (std::uint32_t dword = 0; dword < dwords; ++dword) {
        if ((used & (1u << dword)) != 0u) StoreOutput(code, dword, 4u + dword);
    }
    code.push_back(EndProgram);
    return Make(code, 1u, {.address = address});
}

BdaTestShader MakeBdaLaneReadTestShader(std::uint64_t address, std::uint32_t lanes) {
    const std::array<std::uint32_t, 10> code{0x34020082u, 0xe0301000u | BdaLaneInputWord * 4u, 0x80010201u, WaitForLoads, GlobalAccess(LoadOpcode(32u, 1u), 0, false), 0x03000002u, WaitForLoads, 0xe0701000u, 0x80010301u, EndProgram};
    return Make(code, 4u, {.address = address, .outputBytes = (BdaLaneInputWord + lanes) * 4u}, lanes);
}

BdaTestShader MakeBdaFaultSequenceTestShader(std::initializer_list<BdaAbi::FaultReason> reasons) {
    auto shader = MakeBdaReadTestShader(0x1000u, 32u);
    auto program = UnpackMslModuleWords(shader.code);
    const auto state = program.source.find("const aps5_bda aps5_b = ");
    if (state == std::string::npos) throw std::runtime_error("the Metal text of a guest address read declares no address state");
    program.source.resize(program.source.find('\n', state) + 1u);
    shader.instruction = 0x1234u;
    for (const auto reason : reasons) program.source += "    aps5_bda_fault(aps5_b, " + std::to_string(static_cast<std::uint32_t>(reason)) + "u, 0ul, 4u, 0x1234u);\n";
    program.source += "}\n";
    shader.code = PackMslModuleWords(program);
    return shader;
}

BdaTestShader MakeBdaDwordWriteTestShader(std::uint64_t address, std::span<const std::uint32_t> values) {
    const auto dwords = static_cast<std::uint32_t>(values.size());
    UserData data{.address = address};
    std::ranges::copy(values, data.values.begin());
    std::vector<std::uint32_t> code{ZeroAddress};
    for (std::uint32_t dword = 0; dword < dwords; ++dword) code.push_back(MoveScalar(4u + dword, 8u + dword));
    const auto access = code.size();
    code.insert(code.end(), {GlobalAccess(StoreOpcode(32u, dwords), 0, false), 0x00000401u, EndProgram});
    return Make(code, access, data);
}

BdaTestShader MakeBdaStoreTestShader(std::uint64_t address, std::uint32_t value, std::uint32_t bits, bool coherent) {
    std::vector<std::uint32_t> code{ZeroAddress, MoveScalar(4u, 8u), GlobalAccess(StoreOpcode(bits, 1u), 0, coherent), 0x00000401u, OneInV3};
    StoreOutput(code, 0u, 3u);
    code.push_back(EndProgram);
    return Make(code, 2u, {.address = address, .values = {value}});
}

BdaTestShader MakeBdaRuntimeWriteTestShader(std::uint32_t value, std::uint32_t bits, bool coherent) {
    std::vector<std::uint32_t> code{0xe0340000u | BdaRuntimeAddressWord * 4u, 0x80010500u, WaitForLoads, 0x7e180505u, 0x7e1a0506u, MoveScalar(4u, 8u),
        0xe0000000u | (StoreOpcode(bits, 1u) << 18u) | (coherent ? 0x4000u : 0u), 0x80030400u, OneInV3};
    StoreOutput(code, 0u, 3u);
    code.push_back(EndProgram);
    return Make(code, 6u, {.values = {value}});
}

BdaTestShader MakeBdaStoreLoadTestShader(std::uint64_t store, std::uint64_t load, std::uint32_t value, std::uint32_t bits) {
    std::vector<std::uint32_t> code{ZeroAddress, MoveScalar(4u, 8u), GlobalAccess(StoreOpcode(bits, 1u), 0, false), 0x00000401u, GlobalAccess(LoadOpcode(32u, 1u), 0, false), 0x03020001u, WaitForLoads};
    StoreOutput(code, 0u, 3u);
    code.push_back(EndProgram);
    return Make(code, 2u, {.address = store, .second = load, .values = {value}});
}
