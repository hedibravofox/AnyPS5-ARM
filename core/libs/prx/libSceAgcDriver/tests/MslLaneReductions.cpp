#include "DeviceFeature.hpp"
#include "BdaAbi.hpp"
#include "MslText.hpp"
#include "Recompiler.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace ShaderRecompiler;

constexpr std::array<std::uint32_t, 9> Capabilities{ShaderRecompiler::DeviceFeature::GroupNonUniform, ShaderRecompiler::DeviceFeature::GroupNonUniformBallot, ShaderRecompiler::DeviceFeature::GroupNonUniformShuffle, ShaderRecompiler::DeviceFeature::GroupNonUniformArithmetic, ShaderRecompiler::DeviceFeature::GroupNonUniformQuad, ShaderRecompiler::DeviceFeature::ClipDistance, ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess};

struct Reduction {
    const char* name;
    std::uint32_t identity;
    std::uint32_t vector;
    std::uint32_t scalar;
    const char* call;
    const char* other;
};

constexpr std::array<Reduction, 7> Reductions{{
    {"UMin", 0xffffffffu, 0x26000000u, 0x83800000u, "simd_min(", "simd_max("},
    {"UMax", 0u, 0x28000000u, 0x84800000u, "simd_max(", "simd_min("},
    {"SMin", 0x7fffffffu, 0x22000000u, 0x83000000u, "simd_min(as_type<int>(", "simd_min(("},
    {"SMax", 0x80000000u, 0x24000000u, 0x84000000u, "simd_max(as_type<int>(", "simd_max(("},
    {"IAdd", 0u, 0x4a000000u, 0x80000000u, "simd_sum(", "simd_or("},
    {"AND", 0xffffffffu, 0x36000000u, 0x87000000u, "simd_and(", "simd_or("},
    {"OR", 0u, 0x38000000u, 0x88000000u, "simd_or(", "simd_and("},
}};

void AppendScan(std::vector<std::uint32_t>& code, const Reduction& reduction) {
    if (reduction.identity == 0u || reduction.identity == 0xffffffffu) code.push_back(reduction.identity == 0u ? 0x001a1680u : 0x001a16c1u);
    else code.insert(code.end(), {0x001a16ffu, reduction.identity});
    for (const auto control : {0xff01110du, 0xff01120du, 0xff01140du, 0xff01180du}) code.insert(code.end(), {reduction.vector | 0x001a1afau, control});
}

std::vector<std::uint32_t> HalfWaveScan(const Reduction& reduction) {
    std::vector<std::uint32_t> code{0xbe98047eu, 0x7e160f00u, 0x8786187eu, 0xbeea287eu, 0xd501000du};
    AppendScan(code, reduction);
    code.insert(code.end(), {0xd778100cu, 0x0305830du, reduction.vector | 0x001a190du, 0xbefe046au, 0xd7600006u, 0x00013f0du, 0xd7600007u, 0x00017f0du, reduction.scalar | 0x00080706u, 0x7e020208u, 0xf800180fu, 0x01010101u, 0xbf810000u});
    return code;
}

std::vector<std::uint32_t> RowScan(const Reduction& reduction) {
    std::vector<std::uint32_t> code{0xbe98037eu, 0x7e160f00u, 0x8706187eu, 0xbeea407eu, 0xd501000du};
    AppendScan(code, reduction);
    code.insert(code.end(), {0xbefe036au, 0xd7600006u, 0x00011f0du, 0xd7600007u, 0x00013f0du, reduction.scalar | 0x00080706u, 0x7e020208u, 0xf800180fu, 0x01010101u, 0xbf810000u});
    return code;
}

RecompileRequest Request(ShaderStage stage, std::span<const std::uint32_t> code, std::uint32_t waveSize) {
    RecompileRequest request{};
    request.shader = {stage, 0x30000u, code, 0, {}};
    request.context.waveSize = waveSize;
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 32u;
    request.target.supportedCapabilities = Capabilities;
    request.target.bdaAbiVersion = BdaAbi::Version;
    request.layout.pushConstantSizeBytes = 128u;
    request.useCache = false;
    return request;
}

std::string PixelText(std::span<const std::uint32_t> code, std::uint32_t waveSize, const std::string& name) {
    auto request = Request(ShaderStage::Fragment, code, waveSize);
    ShaderPixelStageInfo pixel{};
    pixel.inputAddr = PixelInputBit(PixelInput::PositionX);
    pixel.posX = true;
    pixel.targetOutputMode[0] = 9u;
    pixel.targetExportMapping.fill(0xe4u);
    request.context.pixel = pixel;
    return MslMain(MslSource(Recompile(request), name), name);
}

void VerifyHalfWaves() {
    for (const auto& reduction : Reductions) {
        const auto name = std::string("wave64 ") + reduction.name + " scan on 32 lanes";
        const auto text = PixelText(HalfWaveScan(reduction), 64u, name);
        RequireMslText(text, ReplaceText(text, reduction.call, reduction.other), name + ": lane 31 is not one SIMD-group reduction", [&](const std::string& body) { return CountText(body, reduction.call) == 1u; });
    }
}

void VerifyRows() {
    for (const auto& reduction : Reductions) {
        const auto name = std::string("wave32 row ") + reduction.name + " scan";
        const auto text = PixelText(RowScan(reduction), 32u, name);
        RequireMslText(text, ReplaceText(text, ">> 4u) == 1u", ">> 4u) == 0u"), name + ": lanes 15 and 31 do not reduce their own rows", [&](const std::string& body) {
            return CountText(body, reduction.call) == 2u && CountText(body, ">> 4u) == 0u ?") == 1u && CountText(body, ">> 4u) == 1u ?") == 1u;
        });
    }
}

void VerifyQuadKeys() {
    auto code = HalfWaveScan(Reductions[0]);
    code.insert(code.begin(), {0x7c0800ffu, 0xbf800000u, 0x87fe6a7eu, 0xbefe0a7eu});
    const std::string name = "wave64 UMin scan of keys under s_wqm_b64";
    const auto text = PixelText(code, 64u, name);
    RequireMslText(text, ReplaceText(text, "quad_min(", "("), name + ": the keys are not combined across each quad first", [](const std::string& body) { return CountText(body, "simd_min(quad_min(") == 1u; });
}

void VerifyFourRowsAreRefused() {
    for (const auto& reduction : Reductions) {
        std::vector<std::uint32_t> code{0xbe98047eu, 0x7e160f00u, 0x8786187eu, 0xbeea287eu, 0xd501000du};
        AppendScan(code, reduction);
        code.insert(code.end(), {0xbefe046au, 0xd760000au, 0x00011f0du, 0xd760000bu, 0x00013f0du, reduction.scalar | 0x000c0b0au, 0xd760000au, 0x00015f0du, reduction.scalar | 0x000c0a0cu, 0xd760000au, 0x00017f0du, reduction.scalar | 0x000c0a0cu, 0x7e02020cu, 0xf800180fu, 0x01010101u, 0xbf810000u});
        const auto name = std::string("wave64 ") + reduction.name + " scan of four rows on 32 lanes";
        std::string given;
        try {
            static_cast<void>(PixelText(code, 64u, name));
        } catch (const std::exception& error) {
            given = error.what();
        }
        if (given.empty()) throw std::runtime_error(name + ": was written, but no host lane holds lanes 47 and 63");
        given.resize(std::min(given.size(), given.find("RecompileRequest:")));
        if (given.find("lane") == std::string::npos) throw std::runtime_error(name + ": refused without naming the lane access: " + given);
        std::cout << name << ": " << given << '\n';
    }
}

void VerifyUnknownScan() {
    auto code = HalfWaveScan(Reductions[0]);
    code.erase(code.begin() + 12, code.begin() + 14);
    try {
        static_cast<void>(PixelText(code, 64u, "wave64 scan without row_shr:8"));
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("a wave64 scan without row_shr:8 was read as a reduction");
}

void VerifyElectedMaximum() {
    static constexpr std::array<std::uint32_t, 41> code{
        0xe00c2000u, 0x80030005u, 0xbf8c3f70u, 0x7e0c0d05u, 0xd5088006u, 0x02020cffu, 0x3d000000u, 0xbe94047eu,
        0xbe9625c1u, 0x7e1402ffu, 0xff800000u, 0xd501000au, 0x00520d0au, 0x201414fau, 0xff01110au, 0x201414fau,
        0xff01120au, 0x201414fau, 0xff01140au, 0x201414fau, 0xff01180au, 0xd7780009u, 0x0305830au, 0x2014130au,
        0xbefe0416u, 0xd7600018u, 0x02013f0au, 0xd7600019u, 0x02017f0au, 0xd5100008u, 0x02003218u, 0x7c240d08u,
        0xbf880002u, 0xe0e00000u, 0x80020800u, 0xbefe0414u, 0xf80008cfu, 0x03020100u, 0xf800020fu, 0x00000000u,
        0xbf810000u,
    };
    alignas(256) static std::array<std::uint32_t, 64> result{};
    alignas(256) static std::array<std::uint32_t, 64> positions{};
    std::vector<std::uint32_t> userData(16, 0u);
    const auto describe = [&](std::size_t at, const void* data, std::uint32_t stride, std::uint32_t count) {
        const auto address = reinterpret_cast<std::uintptr_t>(data);
        userData[at] = static_cast<std::uint32_t>(address);
        userData[at + 1u] = static_cast<std::uint32_t>((address >> 32u) & 0xffffu) | (stride << 16u);
        userData[at + 2u] = count;
        userData[at + 3u] = 0x01016facu;
    };
    describe(8u, result.data(), 4u, 64u);
    describe(12u, positions.data(), 16u, 16u);
    auto request = Request(ShaderStage::Vertex, code, 64u);
    request.context.userData = userData;
    request.context.vertex = ShaderVertexStageInfo{};
    request.target.vertexSubgroups = false;
    const std::string name = "wave64 vertex program that elects one lane for buffer_atomic_fmax";
    const auto text = MslMain(MslSource(Recompile(request), name), name);
    RequireMslText(text, ReplaceText(text, "0xff800000u", "0u"), name + ": the lanes are not one lane and the identity", [](const std::string& body) { return CountText(body, "simd_") == 0u && CountText(body, "0xff800000u") != 0u; });
}

}

int main() {
    try {
        VerifyHalfWaves();
        VerifyRows();
        VerifyQuadKeys();
        VerifyFourRowsAreRefused();
        VerifyUnknownScan();
        VerifyElectedMaximum();
        std::cout << "Metal lane reduction tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        const std::string message(error.what());
        std::cerr << message.substr(0, message.find("RecompileRequest:")) << '\n';
        return 1;
    }
}
