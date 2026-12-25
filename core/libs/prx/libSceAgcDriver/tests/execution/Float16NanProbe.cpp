#include "DeviceFeature.hpp"
#include "prx/libSceAgcDriver/Execution/include/Float16NanProbe.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "Recompiler.hpp"
#include "VulkanTestDevice.hpp"
#include "prx/libSceAgcDriver/tests/MslText.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ShaderRecompiler::ShaderStage;

constexpr std::uint32_t Threads = 64;

alignas(256) constexpr std::array<std::uint32_t, 26> PackedCode{
    0x34020084u, 0x34060085u, 0xe0381000u, 0x80000401u, 0xbf8c3f70u,
    0xcc0f400au, 0x18020b04u,
    0xcc10400bu, 0x18020b04u,
    0xcc0e400cu, 0x1c1a0b04u,
    0xcc0f4a0du, 0x30020b04u,
    0xcc10c00eu, 0x18020d04u,
    0xcc0e330fu, 0x8c1a0b04u,
    0x7e200306u, 0x78200b04u,
    0xcc0ec011u, 0x3c1a0f04u,
    0xe0781000u, 0x80010a03u, 0xe0781010u, 0x80010e03u, 0xbf810000u,
};

alignas(256) constexpr std::array<std::uint32_t, 20> ScalarFmaCode{
    0x34020084u, 0x34060085u, 0xe0381000u, 0x80000401u, 0xbf8c3f70u,
    0xd74b000au, 0x041a0b04u,
    0xd74b980bu, 0x041a0b04u,
    0x7e180306u, 0x6c180b04u,
    0x6e1a0b04u, 0x00003d55u,
    0x701c0b04u, 0x00000001u,
    0xe0781000u, 0x80010a03u, 0xe0701010u, 0x80010e03u, 0xbf810000u,
};

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, 0x31016facu};
}

std::size_t CountSelects(const std::string& text) {
    return CountText(text, " ? ");
}

void VerifyText() {
    constexpr std::array<std::uint32_t, 12> capabilities{
        ShaderRecompiler::DeviceFeature::Shader, ShaderRecompiler::DeviceFeature::GroupNonUniform, ShaderRecompiler::DeviceFeature::GroupNonUniformBallot,
        ShaderRecompiler::DeviceFeature::Int64, ShaderRecompiler::DeviceFeature::PhysicalStorageBufferAddresses, ShaderRecompiler::DeviceFeature::StorageBuffer8BitAccess,
        ShaderRecompiler::DeviceFeature::DenormPreserve, ShaderRecompiler::DeviceFeature::SignedZeroInfNanPreserve, ShaderRecompiler::DeviceFeature::Float16,
        ShaderRecompiler::DeviceFeature::RoundingModeRTE, ShaderRecompiler::DeviceFeature::Int16, ShaderRecompiler::DeviceFeature::FMA,
    };
    constexpr std::array<std::string_view, 6> extensions{
        "SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage", "SPV_KHR_float_controls",
        "SPV_KHR_storage_buffer_storage_class", "SPV_KHR_16bit_storage", "SPV_KHR_fma",
    };
    std::vector<std::uint32_t> input(Threads * 4u), output(Threads * 8u);
    std::vector<std::uint32_t> userData(8, 0u);
    const auto inputDescriptor = BufferDescriptor(input.data(), static_cast<std::uint32_t>(input.size() * 4u));
    const auto outputDescriptor = BufferDescriptor(output.data(), static_cast<std::uint32_t>(output.size() * 4u));
    std::copy(inputDescriptor.begin(), inputDescriptor.end(), userData.begin());
    std::copy(outputDescriptor.begin(), outputDescriptor.end(), userData.begin() + 4);
    ShaderRecompiler::SpirvTarget target{};
    target.vulkanVersion = 0x00403000u;
    target.spirvVersion = 0x00010600u;
    target.subgroupSize = 32;
    target.bdaAbiVersion = 1;
    target.supportedCapabilities = capabilities;
    target.supportedExtensions = extensions;
    target.maxWorkgroupSize = {1024, 1024, 64};
    target.maxWorkgroupInvocations = 1024;
    target.maxWorkgroupSharedMemoryBytes = 49152;
    target.float16DenormPreserve = true;
    const auto compile = [&](std::span<const std::uint32_t> code, bool hostNans, bool ieee, bool hostNanOrder = false) {
        const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{reinterpret_cast<std::uintptr_t>(code.data()), std::as_bytes(code)}}};
        const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1, 1}, 0u, {false, false, false}, false, 1};
        target.float16HostNans = hostNans;
        target.float16HostNanOrder = hostNanOrder;
        ShaderRecompiler::RecompileRequest request{
            {ShaderStage::Compute, reinterpret_cast<std::uintptr_t>(code.data()), code, 0, {}},
            {32, 0, userData, compute, std::nullopt, std::nullopt, memory},
            target,
            {0, 0, 0, 128}
        };
        request.useCache = false;
        request.context.floatMode = ShaderRecompiler::ShaderFloatMode{0xc0u, false, ieee, true};
        return MslMain(MslSource(ShaderRecompiler::Recompile(request), "f16 NaN probe"), "f16 NaN probe");
    };
    for (const auto& [code, name] : {std::pair{std::span<const std::uint32_t>(PackedCode), "packed add, mul, fma and fmac"}, std::pair{std::span<const std::uint32_t>(ScalarFmaCode), "scalar fma forms"}}) {
        const auto selected = compile(code, false, false);
        const auto host = compile(code, true, false);
        Require(CountSelects(host) < CountSelects(selected), std::string("f16 NaN probe: the ") + name + " with float16HostNans and IEEE_MODE clear have " + std::to_string(CountSelects(host)) + " selects, without " + std::to_string(CountSelects(selected)));
    }
    const auto packedIeeeSelected = compile(PackedCode, false, true);
    const auto packedIeeeHost = compile(PackedCode, true, true);
    const auto packedClearHost = compile(PackedCode, true, false);
    Require(CountSelects(packedIeeeHost) < CountSelects(packedIeeeSelected), "f16 NaN probe: the packed forms with float16HostNans and IEEE_MODE set have " + std::to_string(CountSelects(packedIeeeHost)) + " selects, without " + std::to_string(CountSelects(packedIeeeSelected)));
    Require(CountSelects(packedIeeeHost) > CountSelects(packedClearHost), "f16 NaN probe: the packed forms with float16HostNans and IEEE_MODE set dropped the quieting of a NaN result");
    Require(compile(ScalarFmaCode, true, true) == compile(ScalarFmaCode, false, true), "f16 NaN probe: float16HostNans changed the scalar fma forms with IEEE_MODE set");
    for (const bool ieee : {false, true}) {
        const auto host = compile(PackedCode, true, ieee);
        const auto ordered = compile(PackedCode, true, ieee, true);
        Require(CountSelects(ordered) < CountSelects(host), std::string("f16 NaN probe: float16HostNanOrder kept the operand selection of the packed forms with IEEE_MODE ") + (ieee ? "set" : "clear"));
        Require(compile(PackedCode, false, ieee, true) == compile(PackedCode, false, ieee), std::string("f16 NaN probe: float16HostNanOrder without float16HostNans changed the packed forms with IEEE_MODE ") + (ieee ? "set" : "clear"));
        Require(compile(ScalarFmaCode, true, ieee, true) == compile(ScalarFmaCode, true, ieee), std::string("f16 NaN probe: float16HostNanOrder changed the scalar fma forms with IEEE_MODE ") + (ieee ? "set" : "clear"));
    }
}

}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--verify-text") {
            VerifyText();
            std::puts("f16 NaN results drop their selection only when the target says the device returns RDNA's NaN, and keep the quieting with IEEE_MODE set");
            return 0;
        }
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        const auto target = device->Target();
        const auto supports = [&](std::uint32_t capability) {
            return std::ranges::find(target.supportedCapabilities, capability) != target.supportedCapabilities.end();
        };
        if (!supports(ShaderRecompiler::DeviceFeature::Float16) || !supports(ShaderRecompiler::DeviceFeature::RoundingModeRTE) || !supports(ShaderRecompiler::DeviceFeature::DenormPreserve)) {
            std::puts("f16 NaN probe: skipped, the device has no native f16 with RTE rounding and kept denormals");
            return VulkanTestSkipped;
        }
        const auto probe = AgcDriver::ProbeFloat16HostNans(*device, target);
        std::printf("f16 NaN probe: %u of %u results differ from the selected NaN; the device %s its own NaN results; %u of %u differ without the operand selection, which the device %s\n", probe.mismatches, probe.compared, target.float16HostNans ? "keeps" : "does not keep", probe.orderMismatches, probe.orderCompared, target.float16HostNanOrder ? "drops" : "keeps");
        Require(probe.compared != 0u, "f16 NaN probe: nothing was compared");
        Require(!target.float16HostNans || probe.mismatches == 0u, "f16 NaN probe: the device keeps its NaN results although they differ from RDNA's");
        Require(!target.float16HostNanOrder || (target.float16HostNans && probe.orderCompared != 0u && probe.orderMismatches == 0u), "f16 NaN probe: the device drops the operand selection although its NaN order differs from RDNA's");
        Require(target.float16HostNans || probe.mismatches != 0u || std::getenv("APS5_NO_HOST_F16_NANS") != nullptr, "f16 NaN probe: the device matches RDNA but keeps the selection");
        std::puts("f16 NaN probe tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
