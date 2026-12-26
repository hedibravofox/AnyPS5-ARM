#pragma once

#include "DeviceFeature.hpp"
#include "Recompiler.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace ArgumentTablePrograms {

using namespace ShaderRecompiler;

inline constexpr std::array<std::uint32_t, 9> Capabilities{
    DeviceFeature::Shader, DeviceFeature::Int64, DeviceFeature::GroupNonUniform, DeviceFeature::GroupNonUniformBallot, DeviceFeature::GroupNonUniformShuffle,
    DeviceFeature::PhysicalStorageBufferAddresses, DeviceFeature::FragmentShaderPixelInterlock, DeviceFeature::StorageImageReadWithoutFormat, DeviceFeature::StorageImageWriteWithoutFormat};

inline RecompileRequest BaseRequest(ShaderStage stage, std::span<const std::uint32_t> code, std::span<const std::uint32_t> userData) {
    static constexpr std::array<std::string_view, 3> extensions{"SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage", "SPV_KHR_float_controls"};
    RecompileRequest request{};
    request.shader = {stage, 0x20000u, code, 0, {}};
    request.context.waveSize = 32u;
    request.context.userData = userData;
    request.target.vulkanVersion = 0x00403000u;
    request.target.spirvVersion = 0x00010600u;
    request.target.subgroupSize = 32u;
    request.target.bdaAbiVersion = 1u;
    request.target.supportedCapabilities = Capabilities;
    request.target.supportedExtensions = extensions;
    request.target.maxWorkgroupSize = {1024u, 1024u, 64u};
    request.target.maxWorkgroupInvocations = 1024u;
    request.target.maxWorkgroupSharedMemoryBytes = 32768u;
    request.layout = {0, 0, 0, 128};
    request.useCache = false;
    return request;
}

inline RecompileRequest ComputeRequest(std::span<const std::uint32_t> code, std::span<const std::uint32_t> userData, std::uint32_t ldsDwords) {
    auto request = BaseRequest(ShaderStage::Compute, code, userData);
    request.context.compute = ShaderComputeStageInfo{{64u, 1u, 1u}, ldsDwords, {false, false, false}, false, 1u};
    return request;
}

inline constexpr std::array<std::uint32_t, 4> Buffer{0x1000u, 0u, 256u, 0x31016facu};

struct ImageProgram {
    std::array<std::uint32_t, 24> userData{};
    static constexpr std::array<std::uint32_t, 8> Code{0x7e020280u, 0xf09c0f08u, 0x00400200u, 0xf0200f08u, 0x00040200u, 0xe0700000u, 0x80030200u, 0xbf810000u};

    ImageProgram() {
        const std::array<std::uint32_t, 8> image{0x2000u, (56u << 20u) | (3u << 30u), 3u | (15u << 14u), 0x90000facu, 0u, 0u, 0u, 0u};
        std::ranges::copy(image, userData.begin());
        std::ranges::copy(std::array<std::uint32_t, 4>{0u, 0x00fff000u, 0u, 0u}, userData.begin() + 8);
        std::ranges::copy(Buffer, userData.begin() + 12);
        std::ranges::copy(image, userData.begin() + 16);
        userData[16] = 0x3000u;
    }

    [[nodiscard]] RecompileRequest Request() const { return ComputeRequest(Code, userData, 0u); }
};

inline RecompileRequest MergeRequest() {
    static constexpr std::array<std::uint32_t, 7> code{0x7e0802f2u, 0x7e0a0280u, 0x7e0c02f2u, 0x7e0e0280u, 0xf800180fu, 0x07060504u, 0xbf810000u};
    auto request = BaseRequest(ShaderStage::Fragment, code, {});
    request.context.waveSize = 64u;
    request.target.subgroupSize = 64u;
    request.context.pixel = ShaderPixelStageInfo{};
    auto& pixel = *request.context.pixel;
    pixel.targetOutputMode[0] = 9u;
    pixel.targetExportMapping.fill(0xe4u);
    pixel.targetExportPacking[0] = ColorExportPacking::Unorm4_4_4_4;
    TargetMerge merge;
    merge.mask = 0x0fffu;
    merge.packing = ColorExportPacking::Unorm4_4_4_4;
    merge.descriptor = {0x2000u, (11u << 20u) | (3u << 30u), 3u | (15u << 14u), 0x90000facu, 0u, 0u, 0u, 0u};
    pixel.targetMerges.push_back(merge);
    return request;
}

}
