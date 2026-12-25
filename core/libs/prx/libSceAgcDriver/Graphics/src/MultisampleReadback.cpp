#include "prx/libSceAgcDriver/Graphics/include/InternalCompute.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/MultisampleReadbackDepth_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/MultisampleReadbackUint_msl.h"
#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <string_view>

namespace AgcDriver::Graphics {
namespace {

std::uint32_t readbackElementBytes(VkFormat format) {
    switch (format) {
        case VK_FORMAT_R8_UINT: return 1u;
        case VK_FORMAT_R16_UINT: return 2u;
        case VK_FORMAT_R32_UINT: case VK_FORMAT_D32_SFLOAT: return 4u;
        case VK_FORMAT_R32G32_UINT: return 8u;
        case VK_FORMAT_R32G32B32A32_UINT: return 16u;
        default: Require(false, "multisample readback requires an unsigned element view or D32 depth"); return 0u;
    }
}

}

const InternalCompute& TextureDetiler::multisampleReadbackPass(std::uint32_t elementBytes, bool depth) {
    const auto key = elementBytes | (depth ? 32u : 0u);
    for (const auto& entry : readbackPasses) if (entry.first == key) return entry.second;
    constexpr std::array<InternalBindingKind, 2> bindings{InternalBindingKind::StorageBuffer, InternalBindingKind::SampledImage};
    const std::array<std::uint32_t, 1> constants{elementBytes};
    readbackPasses.emplace_back(key, InternalCompute(context, {"multisample readback", depth ? std::string_view(MULTISAMPLE_READBACK_DEPTH_MSL) : std::string_view(MULTISAMPLE_READBACK_UINT_MSL), {64, 1, 1}, bindings, 7u * sizeof(std::uint32_t), constants}));
    return readbackPasses.back().second;
}

void TextureDetiler::DispatchMultisampleReadback(VkCommandBuffer commands, VkFormat format, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, VkImageView arrayView, std::uint32_t width, std::uint32_t height, std::uint32_t layers, std::uint32_t fragments, std::uint32_t firstElement, std::uint32_t elements) {
    GuestMemory::AssertGpuLockHeld("TextureDetiler::DispatchMultisampleReadback");
    const auto elementBytes = readbackElementBytes(format);
    Require(commands != VK_NULL_HANDLE && destination != VK_NULL_HANDLE && arrayView != VK_NULL_HANDLE, "multisample readback requires commands, buffer and array view");
    Require(width != 0u && width <= 16384u && height != 0u && height <= 16384u && layers != 0u && layers <= 8192u, "multisample readback extent is unsupported");
    Require(fragments == 2u || fragments == 4u || fragments == 8u, "multisample readback fragment count is unsupported");
    const auto total = static_cast<std::uint64_t>(width) * height * layers * fragments;
    Require(total <= std::numeric_limits<std::uint32_t>::max() && elements != 0u && static_cast<std::uint64_t>(firstElement) + elements <= total, "multisample readback element range is invalid");
    const auto required = (static_cast<std::uint64_t>(elements) * elementBytes + 3u) & ~3ull;
    const auto alignment = std::max<std::uint64_t>(4u, context.limits.minStorageBufferOffsetAlignment);
    Require(offset % alignment == 0u && bytes >= required && bytes <= context.limits.maxStorageBufferRange && bytes % 4u == 0u && offset <= std::numeric_limits<std::uint64_t>::max() - bytes, "multisample readback buffer range is invalid");
    Require(context.limits.maxComputeWorkGroupInvocations >= 64u && context.limits.maxComputeWorkGroupSize[0] >= 64u && context.limits.maxComputeWorkGroupSize[1] >= 1u && context.limits.maxComputeWorkGroupSize[2] >= 1u && context.limits.maxComputeWorkGroupCount[2] >= 1u, "device does not support the multisample readback workgroup");
    const auto packedElements = elementBytes < 4u ? 4u / elementBytes : 1u;
    const auto threads = (static_cast<std::uint64_t>(elements) + packedElements - 1u) / packedElements;
    const auto groups = (threads + 63u) / 64u;
    const auto groupsX = std::min<std::uint64_t>(groups, context.limits.maxComputeWorkGroupCount[0]);
    Require(groupsX != 0u, "device has no multisample readback workgroups");
    const auto groupsY = (groups + groupsX - 1u) / groupsX;
    Require(groupsY <= context.limits.maxComputeWorkGroupCount[1] && groupsX * groupsY * 64u <= std::numeric_limits<std::uint32_t>::max(), "multisample readback dispatch exceeds device limits");
    const auto& pass = multisampleReadbackPass(elementBytes, format == VK_FORMAT_D32_SFLOAT);
    useActiveRecorder();
    pass.Bind(commands, std::array{InternalBinding::Storage(destination, offset, bytes), InternalBinding::Sampled(arrayView)});
    const std::array<std::uint32_t, 7> push{width, height, layers, fragments, firstElement, elements, static_cast<std::uint32_t>(groupsX * 64u)};
    pass.Dispatch(commands, std::as_bytes(std::span(push)), static_cast<std::uint32_t>(groupsX), static_cast<std::uint32_t>(groupsY), 1u);
}

}
