#include "prx/libSceAgcDriver/Graphics/include/NativeFunctions.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ComputeCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/ImageCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GpuColorTransfer.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/ColorTransfer_msl.h"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/PqToSdr.hpp"
#include "prx/libSceAgcDriver/Graphics/include/HalfFloatScanout.hpp"
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>

namespace AgcDriver::Graphics {
namespace {

constexpr std::size_t PushWords = 5;
constexpr std::array<InternalBindingKind, 4> Bindings{InternalBindingKind::StorageBuffer, InternalBindingKind::StorageBuffer, InternalBindingKind::StorageBuffer, InternalBindingKind::StorageBuffer};

}

GpuColorTransfer::GpuColorTransfer(const Context& context) : context(context), pass(context, {"color transfer", COLOR_TRANSFER_MSL, {8, 8, 1}, Bindings, PushWords * sizeof(std::uint32_t), {}}) {
    const auto& table = HalfFloatScanoutThresholds();
    thresholds = std::make_unique<Buffer>(context, sizeof(table), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    std::memcpy(thresholds->Bytes().data(), table.data(), sizeof(table));
    const auto& luminance = AgcDriver::PqEotfNits();
    pqNits = std::make_unique<Buffer>(context, sizeof(luminance), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    std::memcpy(pqNits->Bytes().data(), luminance.data(), sizeof(luminance));
}

void GpuColorTransfer::prepare(std::uint32_t newWidth, std::uint32_t newHeight, ColorTileMode newMode, std::uint32_t newElementBytes) {
    Require(newElementBytes == 4u || (newElementBytes == 8u && newMode == ColorTileMode::RenderTarget), "color transfer supports 8-byte texels only in the render target layout");
    const ColorTargetLayout layout(newWidth, newHeight, newMode, newElementBytes);
    const auto linearBytes = static_cast<std::size_t>(newWidth) * newHeight * 4u;
    Require(layout.Bytes() <= context.limits.maxStorageBufferRange && linearBytes <= context.limits.maxStorageBufferRange, "color transfer exceeds storage buffer limits");
    Require((newWidth + 7u) / 8u <= context.limits.maxComputeWorkGroupCount[0] && (newHeight + 7u) / 8u <= context.limits.maxComputeWorkGroupCount[1], "color transfer exceeds workgroup limits");
    if (tiled && width == newWidth && height == newHeight && mode == newMode && elementBytes == newElementBytes) return;
    constexpr VkBufferUsageFlags copies = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    auto newTiled = std::make_unique<Buffer>(context, layout.Bytes(), copies);
    auto newTiledDevice = std::make_unique<DeviceBuffer>(context, layout.Bytes(), copies | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    auto newLinear = std::make_unique<DeviceBuffer>(context, linearBytes, copies | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    tiled = std::move(newTiled);
    tiledDevice = std::move(newTiledDevice);
    linear = std::move(newLinear);
    width = newWidth;
    height = newHeight;
    mode = newMode;
    elementBytes = newElementBytes;
}

void GpuColorTransfer::Upload(std::uint64_t address, std::uint32_t newWidth, std::uint32_t newHeight, ColorTileMode newMode, std::uint32_t newElementBytes) {
    prepare(newWidth, newHeight, newMode, newElementBytes);
    const ColorTargetLayout layout(width, height, mode, elementBytes);
    GuestMemory::Read(address, tiled->Bytes(), layout.Alignment());
}

void GpuColorTransfer::convert(VkCommandBuffer commands, bool toTiled, bool swapRedBlue, bool tenBit, bool halfFloat, std::optional<float> pqWhiteNits) {
    Require(commands != VK_NULL_HANDLE && tiled && tiledDevice && linear, "color transfer is not prepared");
    Require(halfFloat == (elementBytes == 8u), "color transfer source does not match the prepared texel size");
    Require(!toTiled || !halfFloat, "color transfer cannot write 16-bit float texels back to the guest");
    // The guest bytes move to video memory with one DMA copy; the shader's scattered accesses stay local.
    RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    CopyBuffer(context, commands, tiled->Handle(), 0, tiledDevice->Handle(), 0, tiledDevice->Size());
    dispatch(commands, toTiled, swapRedBlue, tenBit, mode == ColorTileMode::RenderTarget, halfFloat, pqWhiteNits);
    if (toTiled) {
        CopyBuffer(context, commands, tiledDevice->Handle(), 0, tiled->Handle(), 0, tiledDevice->Size());
        RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
    }
}

void GpuColorTransfer::dispatch(VkCommandBuffer commands, bool toTiled, bool swapRedBlue, bool tenBit, bool tiledSource, bool halfFloat, std::optional<float> pqWhiteNits) {
    Require(!pqWhiteNits || (!toTiled && !tenBit && !halfFloat && elementBytes == 4u && std::isfinite(*pqWhiteNits) && *pqWhiteNits >= 1.0f), "color transfer converts PQ texels of 4 bytes to an 8-bit linear output with a white level of at least 1 nit");
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    const auto barrier = PipelineBarrierFunction(context);
    barrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &before, 0, nullptr, 0, nullptr);
    const std::array<std::uint32_t, PushWords> push{width, height, (width + 127u) / 128u, (toTiled ? 1u : 0u) | (swapRedBlue ? 2u : 0u) | (tiledSource ? 4u : 0u) | (tenBit ? 8u : 0u) | (halfFloat ? 16u : 0u) | (pqWhiteNits ? 32u : 0u), std::bit_cast<std::uint32_t>(pqWhiteNits.value_or(0.0f))};
    pass.Bind(commands, std::array{InternalBinding::Storage(tiledDevice->Handle(), 0, tiledDevice->Size()), InternalBinding::Storage(linear->Handle(), 0, linear->Size()), InternalBinding::Storage(thresholds->Handle(), 0, sizeof(HalfFloatScanoutThresholds())), InternalBinding::Storage(pqNits->Handle(), 0, sizeof(AgcDriver::PqEotfNits()))});
    pass.Dispatch(commands, std::as_bytes(std::span(push)), (width + 7u) / 8u, (height + 7u) / 8u, 1);
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &after, 0, nullptr, 0, nullptr);
}

void GpuColorTransfer::DetileImage(VkCommandBuffer commands, VkImage image, VkImageLayout layout, std::uint32_t newWidth, std::uint32_t newHeight, ColorTileMode newMode, bool swapRedBlue, bool tenBit, bool halfFloat, std::uint32_t layer) {
    Require(commands != VK_NULL_HANDLE && image != VK_NULL_HANDLE, "color transfer image source is unavailable");
    prepare(newWidth, newHeight, newMode, halfFloat ? 8u : 4u);
    Require(tiledDevice->Size() >= static_cast<VkDeviceSize>(width) * height * elementBytes, "color transfer buffer is smaller than the image");
    RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
    copy.imageExtent = {width, height, 1};
    CopyImageToBuffer(context, commands, image, layout, tiledDevice->Handle(), 1, &copy);
    dispatch(commands, false, swapRedBlue, tenBit, false, halfFloat, std::nullopt);
}

void GpuColorTransfer::Detile(VkCommandBuffer commands, bool swapRedBlue, bool tenBit, bool halfFloat, std::optional<float> pqWhiteNits) {
    convert(commands, false, swapRedBlue, tenBit, halfFloat, pqWhiteNits);
}

void GpuColorTransfer::Tile(VkCommandBuffer commands) {
    convert(commands, true, false);
}

void GpuColorTransfer::WriteBack(std::uint64_t address) {
    Require(tiled != nullptr, "color transfer is not prepared for writeback");
    Require(elementBytes == 4u, "color transfer cannot write 16-bit float texels back to the guest");
    const ColorTargetLayout layout(width, height, mode, elementBytes);
    GuestMemory::Write(address, tiled->Bytes(), layout.Alignment());
}

VkBuffer GpuColorTransfer::LinearBuffer() const {
    Require(linear != nullptr, "color transfer is not prepared");
    return linear->Handle();
}

RenderTarget& GpuColorTransfer::Target(const ColorTarget& color, bool blending) {
    if (!target || targetExtent.width != color.extent.width || targetExtent.height != color.extent.height || targetFormat != color.format || targetBlending != blending) {
        auto replacement = std::make_unique<RenderTarget>(context, color, blending);
        target = std::move(replacement);
        targetExtent = color.extent;
        targetFormat = color.format;
        targetBlending = blending;
    }
    return *target;
}

}
