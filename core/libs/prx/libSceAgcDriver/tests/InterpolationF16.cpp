#include "Recompiler.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using ShaderRecompiler::PixelInput;
using ShaderRecompiler::PixelInputBit;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Fp16Input = 0x03080000u;
constexpr std::uint32_t Fp16DefaultHighInput = 0x01580000u;

alignas(256) constexpr std::array<std::uint32_t, 47> PixelCode{
    0x7e080f02u, 0x7e0a0f03u, 0xd5430006u, 0x0411ff05u, 0x000000c0u, 0x7e300300u, 0x7e320301u, 0xd742001au,
    0x00020000u, 0x7e3602ffu, 0xabcd0000u, 0xd75a001bu, 0x046a0200u, 0xd7420008u, 0x00020100u, 0x7e3802ffu,
    0x00001234u, 0xd75a401cu, 0x04220300u, 0x7e1e02ffu, 0x4500bc00u, 0xd743001du, 0x043e0140u, 0x7e3c0280u,
    0xd75a001eu, 0x04760340u, 0x7e3e0280u, 0xd75a801fu, 0x046a0200u, 0xd7420020u, 0x00020181u, 0xd7420021u,
    0x000201c1u, 0xd7420022u, 0x40020000u, 0xd7430023u, 0x043e0000u, 0xe0782000u, 0x80011806u, 0xe0782010u,
    0x80011c06u, 0xe0782020u, 0x80012006u, 0x7e0e02f2u, 0xf800180fu, 0x07070707u, 0xbf810000u,
};

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::logic_error(message);
}

ShaderRecompiler::RecompileResult RecompilePixel(std::span<const std::uint32_t> code, std::uint32_t waveSize, std::uint32_t input0, ShaderRecompiler::ShaderFloatMode floatMode = {0xf0u, true, true, false}) {
    ShaderRecompiler::ShaderPixelStageInfo pixel{};
    pixel.wave32 = waveSize == 32u;
    pixel.interpolatorCount = 2;
    pixel.interpolatorSettings[0] = input0;
    pixel.interpolatorSettings[1] = Fp16DefaultHighInput;
    pixel.inputAddr = PixelInputBit(PixelInput::PerspectiveCenter) | PixelInputBit(PixelInput::PositionX) | PixelInputBit(PixelInput::PositionY);
    pixel.hasPerspectiveCenterVgpr = true;
    pixel.posX = true;
    pixel.posY = true;
    pixel.targetOutputMode[0] = 9;
    pixel.targetExportMapping.fill(0xe4u);
    const std::vector<std::uint32_t> userData{0u, 0u, 0u, 0u, 0x10000000u, 48u << 16u, 24576u, 0x01016facu};
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
    ShaderRecompiler::SpirvTarget target{};
    target.vulkanVersion = 0x00401000u;
    target.spirvVersion = 0x00010300u;
    target.subgroupSize = 64;
    target.fragmentShaderBarycentricEnabled = true;
    ShaderRecompiler::RecompileRequest request{
        {ShaderStage::Fragment, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
        {waveSize, 0, userData, std::nullopt, pixel, std::nullopt, memory},
        target,
        {0, 0, 0, 128}
    };
    request.useCache = false;
    request.context.floatMode = floatMode;
    return ShaderRecompiler::Recompile(request);
}

void ExpectFailure(std::span<const std::uint32_t> code, std::uint32_t input0, const char* expected, const std::string& message, ShaderRecompiler::ShaderFloatMode floatMode = {0xf0u, true, true, false}) {
    try {
        static_cast<void>(RecompilePixel(code, 64u, input0, floatMode));
    } catch (const std::exception& error) {
        Require(std::string(error.what()).find(expected) != std::string::npos, message + ": " + error.what());
        return;
    }
    throw std::logic_error(message);
}

void ExpectRejected(std::uint32_t word0, std::uint32_t word1, const char* expected, const char* message) {
    alignas(256) const std::array<std::uint32_t, 3> code{word0, word1, 0xbf810000u};
    ExpectFailure(code, Fp16Input, expected, message);
}

}

int main() {
    try {
        for (const auto waveSize : {64u, 32u}) {
            const auto result = RecompilePixel(PixelCode, waveSize, Fp16Input);
            const auto what = "16-bit interpolation wave" + std::to_string(waveSize);
            Require(result.msl.empty(), what + ": Metal text was written for per-vertex 16-bit inputs");
            Require(result.mslRefusal.find("per-vertex pixel input") != std::string::npos, what + ": the refusal does not name the per-vertex input: " + result.mslRefusal);
        }
        ExpectFailure(PixelCode, 0x03000000u, "without FP16_INTERP_MODE", "16-bit interpolation of a 32-bit input was accepted");
        ExpectFailure(PixelCode, 0x03080420u, "passes its vertices through unchanged", "16-bit interpolation of a pass-through input was accepted");
        ExpectFailure(PixelCode, Fp16Input, "needs f32 directed rounding", "16-bit interpolation accepted f32 directed rounding", {0xf1u, true, true, false});
        ExpectRejected(0xd75a001bu, 0x0c6a0200u, "interpolation modifiers", "v_interp_p2_f16 accepted an output modifier");
        ExpectRejected(0xd75a081bu, 0x046a0200u, "interpolation modifiers", "v_interp_p2_f16 accepted op_sel");
        ExpectRejected(0xd742001au, 0x20020000u, "interpolation modifiers", "v_interp_p1ll_f16 accepted a negated attribute");
        ExpectRejected(0xd742001au, 0x00000000u, "not a vector register", "v_interp_p1ll_f16 accepted a scalar I coordinate");
        ExpectRejected(0xd743001du, 0x003e0140u, "not a vector register", "v_interp_p1lv_f16 accepted a scalar P0");
        std::puts("16-bit interpolation tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
