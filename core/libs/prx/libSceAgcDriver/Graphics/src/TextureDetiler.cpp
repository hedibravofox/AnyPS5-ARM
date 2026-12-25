#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/BufferCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalCompute.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureSwizzleEquations.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/TextureDetile_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/TextureDetileImage_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/TextureDetileImageWords_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/TextureDetileWords_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/CmaskClear_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/HtileClearCheck_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/TextureRepack_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/DepthConvert_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/Bc1Decode_msl.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace AgcDriver::Graphics {

namespace {

struct Push {
    std::uint32_t srcBase;
    std::uint32_t dstBase;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t pitchBytes;
    std::uint32_t blocksPerRow;
    std::uint32_t tail;
    std::uint32_t tailX;
    std::uint32_t tailY;
    std::uint32_t elementBytes;
    std::uint32_t slice;
    std::uint32_t rangeBegin;
    std::uint32_t rangeEnd;
    std::uint32_t tiledBase;
    std::uint32_t linearBase;
    std::uint32_t columnBegin;
    std::uint32_t rowBegin;
    std::uint32_t pipeBankXor;
    std::uint32_t splitStride;
    std::uint32_t singlePhase;
};

std::uint32_t SinglePhase(const DetileWindow& window, std::uint64_t sourceBase, bool retile) {
    if (!window.singleBlocks || retile) return 0xffffffffu;
    return static_cast<std::uint32_t>((window.singleBlockOffset - sourceBase) & 255u);
}

std::uint32_t BlockBytesFor(TextureTileMode tileMode) {
    switch (tileMode) {
        case TextureTileMode::kLinear: return 0u;
        case TextureTileMode::kStandard256B:
        case TextureTileMode::kD256B: return 256u;
        case TextureTileMode::kStandard4KB:
        case TextureTileMode::kD4KB:
        case TextureTileMode::kS4KBX:
        case TextureTileMode::kD4KBX: return 4096u;
        case TextureTileMode::kStandard64KB:
        case TextureTileMode::kD64KB:
        case TextureTileMode::kS64KBT:
        case TextureTileMode::kD64KBT:
        case TextureTileMode::kZ64KBX:
        case TextureTileMode::kS64KBX:
        case TextureTileMode::kD64KBX:
        case TextureTileMode::kR64KBX: return 65536u;
    }
    throw std::runtime_error("AGC graphics: TextureDetiler encountered an unknown tile mode");
}

std::uint32_t PipelineKey(TextureTileMode tileMode, std::uint32_t elementBytes, bool retile, bool thick, bool image) {
    return (image ? 1u << 18 : 0u) | (thick ? 1u << 17 : 0u) | (retile ? 1u << 16 : 0u) | (static_cast<std::uint32_t>(tileMode) << 8) | elementBytes;
}

std::vector<DetileWindow> OversizedBands(const Context& context, TextureTileMode tileMode, std::uint32_t elementBytes, const TileMipLayout& layout, bool thick, bool linearBuffer, const DetileWindow& window) {
    const bool whole = window.rangeBegin == 0 && window.rangeEnd == 0xffffffffu && window.tiledBase == 0 && window.linearBase == 0 && window.linearBytes == 0 && window.columnBegin == 0 && window.columnEnd == 0 && window.rowBegin == 0 && window.rowEnd == 0;
    if (!whole || layout.tail || thick || layout.gcnMicroTiled || layout.gcnSplitStride != 0 || IsGcnTiled(tileMode) || layout.height == 0 || layout.tiledSize > UINT32_MAX || (linearBuffer && layout.linearSize > UINT32_MAX)) return {};
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const std::uint64_t limit = context.limits.maxStorageBufferRange;
    if (limit <= alignment + 4u) return {};
    const auto budget = limit - alignment - 4u;
    const bool linear = tileMode == TextureTileMode::kLinear;
    const auto block = linear ? std::array<std::uint32_t, 3>{0u, 0u, 1u} : ThinBlockLayout(tileMode, elementBytes);
    const std::uint64_t rowHeight = block[2];
    const std::uint64_t tiledPerRow = linear ? layout.pitchBytes : static_cast<std::uint64_t>(layout.blocksPerRow) * block[0];
    const std::uint64_t linearPerRow = rowHeight * layout.pitchBytes;
    if (rowHeight == 0 || tiledPerRow == 0) return {};
    const auto rowsPerBand = budget / std::max(tiledPerRow, linearBuffer ? linearPerRow : std::uint64_t{0});
    if (rowsPerBand == 0) return {};
    std::vector<DetileWindow> bands;
    const auto blockRows = (layout.height + rowHeight - 1u) / rowHeight;
    for (std::uint64_t row = 0; row < blockRows; row += rowsPerBand) {
        const auto rows = std::min(rowsPerBand, blockRows - row);
        DetileWindow band{};
        band.rangeBegin = static_cast<std::uint32_t>(row * tiledPerRow);
        band.rangeEnd = static_cast<std::uint32_t>(std::min<std::uint64_t>(layout.tiledSize, (row + rows) * tiledPerRow));
        band.tiledBase = band.rangeBegin;
        band.rowBegin = static_cast<std::uint32_t>(row * rowHeight);
        band.rowEnd = static_cast<std::uint32_t>(std::min<std::uint64_t>(layout.height, (row + rows) * rowHeight));
        band.linearBase = linearBuffer ? band.rowBegin * layout.pitchBytes : 0u;
        band.linearBytes = linearBuffer ? std::min<std::uint64_t>(layout.linearSize - band.linearBase, static_cast<std::uint64_t>(band.rowEnd - band.rowBegin) * layout.pitchBytes) : 0u;
        band.pipeBankXor = window.pipeBankXor;
        band.singleBlocks = window.singleBlocks;
        band.singleBlockOffset = window.singleBlockOffset + band.tiledBase;
        if (band.rangeBegin < band.rangeEnd) bands.push_back(band);
    }
    return bands;
}

constexpr std::array<InternalBindingKind, 2> BufferPair{InternalBindingKind::StorageBuffer, InternalBindingKind::StorageBuffer};
constexpr std::array<InternalBindingKind, 2> BufferAndImage{InternalBindingKind::StorageBuffer, InternalBindingKind::StorageImage};
constexpr std::array<InternalBindingKind, 3> BufferTriple{InternalBindingKind::StorageBuffer, InternalBindingKind::StorageBuffer, InternalBindingKind::StorageBuffer};
constexpr std::array<InternalBindingKind, 3> BufferPairAndImage{InternalBindingKind::StorageBuffer, InternalBindingKind::StorageBuffer, InternalBindingKind::StorageImage};

const InternalCompute& PassFor(std::optional<InternalCompute>& pass, const Context& context, const InternalComputeProgram& program) {
    if (!pass) pass.emplace(context, program);
    return *pass;
}

}

TextureDetiler::TextureDetiler(const Context& context) : context(context), passes(std::make_shared<Passes>()) {
}

TextureDetiler::~TextureDetiler() {
    if (!recorders.empty()) retireToRecorders();
}

void TextureDetiler::retireToRecorders() noexcept {
    const auto keepForever = [&] { static_cast<void>(new (std::nothrow) std::shared_ptr<Passes>(passes)); };
    try {
        std::lock_guard gpu(GuestMemory::GpuMutex());
        for (const auto& [recorder, id] : recorders) {
            if (Recorder::Alive(id) && !recorder->Idle() && !recorder->KeepWithOutstanding(passes)) {
                keepForever();
                return;
            }
        }
    } catch (...) {
        keepForever();
    }
}

void TextureDetiler::bind(const InternalCompute& pass, VkCommandBuffer commands, std::span<const InternalBinding> bindings) {
    if (auto* recorder = Recorder::Active(); recorder != nullptr) {
        const std::pair used{recorder, recorder->Id()};
        if (std::find(recorders.begin(), recorders.end(), used) == recorders.end()) recorders.push_back(used);
    }
    pass.Bind(commands, bindings);
}

VkFormat TextureDetiler::ImageElementFormat(std::uint32_t elementBytes) {
    switch (elementBytes) {
        case 1: return VK_FORMAT_R8_UINT;
        case 2: return VK_FORMAT_R16_UINT;
        case 4: return VK_FORMAT_R32_UINT;
        case 8: return VK_FORMAT_R32G32_UINT;
        case 16: return VK_FORMAT_R32G32B32A32_UINT;
        default: return VK_FORMAT_UNDEFINED;
    }
}

bool TextureDetiler::UsesWordGroups(bool wordGroupsFaulty, std::uint32_t elementBytes, bool equation, bool retile, bool image) {
    if (wordGroupsFaulty || elementBytes >= 4u) return false;
    return image ? retile && !equation : !retile || !equation;
}

const InternalCompute& TextureDetiler::detilePass(TextureTileMode tileMode, std::uint32_t elementBytes, bool retile, bool thick, bool image) {
    Require(std::has_single_bit(elementBytes) && elementBytes <= 16u, "unsupported element size for texture detiling");
    const auto key = PipelineKey(tileMode, elementBytes, retile, thick, image);
    for (const auto& entry : passes->detile) {
        if (entry.key == key) return entry.pass;
    }
    // Constants 0-3 select element size, block size, addressing family and direction; 4-19 carry the
    // per-bit XOR equation for the equation family (2); 20-21 override the block extent in elements.
    const bool gcn = IsGcnTiled(tileMode);
    std::array<std::uint32_t, 26> values{elementBytes, gcn ? 0u : BlockBytesFor(tileMode), tileMode == TextureTileMode::kLinear ? 0u : 1u, retile ? 1u : 0u};
    if (gcn) {
        Require(!thick || IsGcnThick(tileMode), "PS4 thin tiled surfaces are detiled thin");
        const auto geometry = GcnTiling(tileMode, elementBytes);
        values[1] = geometry.blockBytes;
        values[2] = 2u;
        std::copy(geometry.equation.begin(), geometry.equation.end(), values.begin() + 4);
        values[20] = geometry.blockWidth;
        values[21] = geometry.blockHeight;
        std::copy(geometry.splitMasks.begin(), geometry.splitMasks.end(), values.begin() + 22);
    } else if (thick) {
        const auto thickMode = tileMode == TextureTileMode::kStandard4KB ? 0x105u : tileMode == TextureTileMode::kS4KBX ? 0x115u : tileMode == TextureTileMode::kStandard64KB ? 0x109u : tileMode == TextureTileMode::kS64KBX ? 0x119u : tileMode == TextureTileMode::kD64KBX ? 0x11au : 0u;
        Require(thickMode != 0, "3D textures are only detiled thick from SW_4KB_S, SW_4KB_S_X, SW_64KB_S, SW_64KB_S_X or SW_64KB_D_X");
        const auto* equation = FindTextureSwizzleEquation(thickMode, elementBytes);
        Require(equation != nullptr, "no thick swizzle equation for the element size");
        values[2] = 2u;
        std::copy(equation->bits.begin(), equation->bits.end(), values.begin() + 4);
        const auto extent = ThickBlockExtent(tileMode, elementBytes);
        values[20] = extent[0];
        values[21] = extent[1];
    } else if (const auto mode = EquationSwizzleMode(tileMode); mode != 0) {
        const auto* equation = FindTextureSwizzleEquation(mode, elementBytes);
        if (equation == nullptr) Require(false, "no swizzle equation for tile mode " + std::to_string(mode) + " at " + std::to_string(elementBytes) + " bytes per element");
        values[2] = 2u;
        std::copy(equation->bits.begin(), equation->bits.end(), values.begin() + 4);
    }
    const bool words = UsesWordGroups(context.detileWordGroupsFaulty, elementBytes, values[2] == 2u, retile, image);
    const std::string_view msl = image ? (words ? std::string_view(TEXTURE_DETILE_IMAGE_WORDS_MSL) : std::string_view(TEXTURE_DETILE_IMAGE_MSL)) : (words ? std::string_view(TEXTURE_DETILE_WORDS_MSL) : std::string_view(TEXTURE_DETILE_MSL));
    passes->detile.push_back({key, words, InternalCompute(context, {"texture detile", msl, {8, 8, 1}, image ? BufferAndImage : BufferPair, sizeof(Push), values})});
    return passes->detile.back().pass;
}

std::uint32_t TextureDetiler::layerBankXor(TextureTileMode tileMode, std::uint32_t elementBytes, const TileMipLayout& layout, std::uint32_t layer) {
    if (layout.gcnMicroTiled || !IsGcnMacroTiled(tileMode)) return 0u;
    const auto key = (static_cast<std::uint32_t>(tileMode) << 8u) | elementBytes;
    for (const auto& entry : gcnGeometries) {
        if (entry.first == key) return GcnLayerBankXor(entry.second, layer);
    }
    return GcnLayerBankXor(gcnGeometries.emplace_back(key, GcnTiling(tileMode, elementBytes)).second, layer);
}

void TextureDetiler::checkWindow(const TileMipLayout& layout, const DetileWindow& window, std::uint32_t& columnEnd, std::uint32_t& rowEnd) const {
    Require(layout.width != 0 && layout.height != 0, "texture detiling requires a non-empty mip layout");
    Require(layout.tiledSize != 0 && layout.linearSize != 0, "texture detiling requires a non-empty mip layout");
    columnEnd = window.columnEnd != 0 ? std::min(window.columnEnd, layout.width) : layout.width;
    rowEnd = window.rowEnd != 0 ? std::min(window.rowEnd, layout.height) : layout.height;
    if (!(window.columnBegin < columnEnd && window.rowBegin < rowEnd)) Require(false, "texture detiling window lies outside the mip: columns " + std::to_string(window.columnBegin) + ".." + std::to_string(columnEnd) + ", rows " + std::to_string(window.rowBegin) + ".." + std::to_string(rowEnd) + " of " + std::to_string(layout.width) + "x" + std::to_string(layout.height));
}

void TextureDetiler::Dispatch(VkCommandBuffer commands, TextureTileMode tileMode, std::uint32_t elementBytes, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, const TileMipLayout& layout, bool retile, std::uint32_t slice, bool thick, const DetileWindow& window) {
    Require(!(window.singleBlocks && retile), "single-block expansion applies to detiling only");
    Require(commands != VK_NULL_HANDLE, "texture detiling requires an active command buffer");
    Require(window.rangeBegin < window.rangeEnd && window.tiledBase <= window.rangeBegin, "texture detiling window is empty");
    Require(source != VK_NULL_HANDLE && destination != VK_NULL_HANDLE, "texture detiling requires source and destination buffers");
    std::uint32_t columnEnd = 0, rowEnd = 0;
    checkWindow(layout, window, columnEnd, rowEnd);
    const auto& pass = detilePass(MipTileMode(tileMode, layout), elementBytes, retile, thick && !(IsGcnThick(tileMode) && layout.gcnMicroTiled));
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const auto sourceDescriptorOffset = sourceOffset - sourceOffset % alignment;
    const auto destinationDescriptorOffset = destinationOffset - destinationOffset % alignment;
    const auto sourceBase = sourceOffset - sourceDescriptorOffset;
    const auto destinationBase = destinationOffset - destinationDescriptorOffset;
    Require(sourceBase <= UINT32_MAX && destinationBase <= UINT32_MAX, "texture detiling buffer offset exceeds addressable range");
    // A window covers the mip's bytes from its base to the range's end (tiled) or the last row the
    // range can touch (linear).
    const std::uint64_t tiledBytes = window.rangeEnd == 0xffffffffu ? layout.tiledSize : std::min<std::uint64_t>(layout.tiledSize, window.rangeEnd) - window.tiledBase;
    const std::uint64_t linearBytes = window.linearBytes != 0 ? window.linearBytes : layout.linearSize - std::min<std::uint64_t>(window.linearBase, layout.linearSize);
    const auto sourceRange = (sourceBase + (retile ? linearBytes : tiledBytes) + 3) / 4 * 4;
    const auto destinationRange = (destinationBase + (retile ? tiledBytes : linearBytes) + 3) / 4 * 4;
    if (sourceRange > context.limits.maxStorageBufferRange || destinationRange > context.limits.maxStorageBufferRange) {
        const auto bands = OversizedBands(context, tileMode, elementBytes, layout, thick, true, window);
        for (const auto& band : bands) Dispatch(commands, tileMode, elementBytes, source, sourceOffset + (retile ? band.linearBase : band.tiledBase), destination, destinationOffset + (retile ? band.tiledBase : band.linearBase), layout, retile, slice, thick, band);
        if (!bands.empty()) return;
    }
    Require(sourceRange <= context.limits.maxStorageBufferRange && destinationRange <= context.limits.maxStorageBufferRange, "texture detiling buffer range exceeds device limits");
    bind(pass, commands, std::array{InternalBinding::Storage(source, sourceDescriptorOffset, sourceRange), InternalBinding::Storage(destination, destinationDescriptorOffset, destinationRange)});
    Push push{};
    push.srcBase = static_cast<std::uint32_t>(sourceBase);
    push.dstBase = static_cast<std::uint32_t>(destinationBase);
    push.width = layout.width;
    push.height = layout.height;
    push.pitchBytes = layout.pitchBytes;
    push.blocksPerRow = layout.blocksPerRow;
    push.tail = layout.tail ? 1u : 0u;
    push.tailX = layout.tailX;
    push.tailY = layout.tailY;
    push.elementBytes = elementBytes;
    push.slice = slice;
    push.rangeBegin = window.rangeBegin;
    push.rangeEnd = window.rangeEnd;
    push.tiledBase = window.tiledBase;
    push.linearBase = window.linearBase;
    push.columnBegin = window.columnBegin;
    push.rowBegin = window.rowBegin;
    push.pipeBankXor = window.pipeBankXor ^ layerBankXor(tileMode, elementBytes, layout, slice);
    push.splitStride = layout.gcnSplitStride;
    push.singlePhase = SinglePhase(window, sourceBase, retile);
    const auto groupsX = (columnEnd - window.columnBegin + 7u) / 8u;
    const auto groupsY = (rowEnd - window.rowBegin + 7u) / 8u;
    pass.Dispatch(commands, std::as_bytes(std::span(&push, 1)), groupsX, groupsY, 1);
}

void TextureDetiler::DispatchRepack(VkCommandBuffer commands, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, std::uint64_t bytes, TextureRepack repack) {
    Require(commands != VK_NULL_HANDLE && source != VK_NULL_HANDLE && destination != VK_NULL_HANDLE, "a texel repack needs a command buffer and its buffers");
    const std::uint64_t texelBytes = repack == TextureRepack::Rotate1_5_5_5 ? 2u : 4u;
    Require(bytes != 0 && bytes % texelBytes == 0 && sourceOffset % texelBytes == 0 && destinationOffset % 4u == sourceOffset % 4u, "a texel repack needs whole aligned texels");
    const std::uint32_t skipLow = sourceOffset % 4u != 0u ? 1u : 0u;
    const std::uint32_t skipHigh = (sourceOffset + bytes) % 4u != 0u ? 1u : 0u;
    bytes += sourceOffset % 4u + 2u * skipHigh;
    sourceOffset -= sourceOffset % 4u;
    destinationOffset -= destinationOffset % 4u;
    const auto& pass = PassFor(passes->repack, context, {"texel repack", TEXTURE_REPACK_MSL, {64, 1, 1}, BufferPair, 7u * sizeof(std::uint32_t), {}});
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const auto sourceDescriptorOffset = sourceOffset - sourceOffset % alignment;
    const auto destinationDescriptorOffset = destinationOffset - destinationOffset % alignment;
    const auto sourceRange = sourceOffset - sourceDescriptorOffset + bytes;
    const auto destinationRange = destinationOffset - destinationDescriptorOffset + bytes;
    Require(sourceRange <= context.limits.maxStorageBufferRange && destinationRange <= context.limits.maxStorageBufferRange, "a texel repack exceeds the device's storage buffer range");
    const auto words = bytes / 4u;
    if (skipLow != 0u || skipHigh != 0u) RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    constexpr std::uint64_t rowWords = 64u * 1024u;
    const auto rows = (words + rowWords - 1u) / rowWords;
    Require(words <= UINT32_MAX && rows <= context.limits.maxComputeWorkGroupCount[1], "a texel repack exceeds the device's dispatch limits");
    bind(pass, commands, std::array{InternalBinding::Storage(source, sourceDescriptorOffset, sourceRange), InternalBinding::Storage(destination, destinationDescriptorOffset, destinationRange)});
    const std::array<std::uint32_t, 7> push{static_cast<std::uint32_t>(sourceOffset - sourceDescriptorOffset), static_cast<std::uint32_t>(destinationOffset - destinationDescriptorOffset), static_cast<std::uint32_t>(words), static_cast<std::uint32_t>(std::min(words, rowWords)), static_cast<std::uint32_t>(repack), skipLow, skipHigh};
    pass.Dispatch(commands, std::as_bytes(std::span(push)), static_cast<std::uint32_t>((std::min(words, rowWords) + 63u) / 64u), static_cast<std::uint32_t>(rows), 1);
}

void TextureDetiler::DispatchDepthConvert(VkCommandBuffer commands, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, std::uint32_t width, std::uint32_t rows, std::uint32_t sourceRowPitchBytes, std::uint32_t destinationRowPitchBytes, VkFormat depthFormat, bool toDepth, const std::function<void(std::function<void()>)>& registerValidation) {
    Require(static_cast<bool>(registerValidation), "a depth conversion needs a validation owner");
    Require(commands != VK_NULL_HANDLE && source != VK_NULL_HANDLE && destination != VK_NULL_HANDLE, "a depth conversion needs a command buffer and its buffers");
    Require(depthFormat == VK_FORMAT_D24_UNORM_S8_UINT || depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT, "a depth conversion needs D24_UNORM_S8_UINT or D32_SFLOAT_S8_UINT");
    Require(width != 0 && rows != 0, "a depth conversion needs a non-empty rectangle");
    Require(sourceOffset % 4u == 0 && destinationOffset % 4u == 0, "a depth conversion needs word-aligned buffers");
    const std::uint32_t pairCount = (width + 1u) / 2u;
    const std::uint32_t sourceWordsInRow = toDepth ? pairCount : width;
    const std::uint32_t destinationWordsInRow = toDepth ? width : pairCount;
    Require(sourceRowPitchBytes % 4u == 0 && destinationRowPitchBytes % 4u == 0, "a depth conversion needs word-aligned rows");
    Require(sourceRowPitchBytes / 4u >= sourceWordsInRow && destinationRowPitchBytes / 4u >= destinationWordsInRow, "a depth conversion needs rows that hold their words");
    const std::uint32_t sourceWordsPerRow = sourceRowPitchBytes / 4u;
    const std::uint32_t destinationWordsPerRow = destinationRowPitchBytes / 4u;
    const std::uint32_t mode = (toDepth ? 0u : 2u) + (depthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT ? 1u : 0u);
    const auto& pass = PassFor(passes->depthConvert, context, {"depth convert", DEPTH_CONVERT_MSL, {8, 8, 1}, BufferTriple, 8u * sizeof(std::uint32_t), {}});
    auto fault = std::make_shared<Buffer>(context, 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    std::memset(fault->Bytes().data(), 0, 4);
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const auto sourceDescriptorOffset = sourceOffset - sourceOffset % alignment;
    const auto destinationDescriptorOffset = destinationOffset - destinationOffset % alignment;
    const auto sourceBase = (sourceOffset - sourceDescriptorOffset) / 4u;
    const auto destinationBase = (destinationOffset - destinationDescriptorOffset) / 4u;
    Require(sourceBase <= UINT32_MAX && destinationBase <= UINT32_MAX, "a depth conversion buffer offset exceeds the addressable range");
    const auto sourceRange = sourceBase * 4u + static_cast<std::uint64_t>(rows - 1u) * sourceRowPitchBytes + static_cast<std::uint64_t>(sourceWordsInRow) * 4u;
    const auto destinationRange = destinationBase * 4u + static_cast<std::uint64_t>(rows - 1u) * destinationRowPitchBytes + static_cast<std::uint64_t>(destinationWordsInRow) * 4u;
    Require(sourceRange <= context.limits.maxStorageBufferRange && destinationRange <= context.limits.maxStorageBufferRange, "a depth conversion exceeds the device's storage buffer range");
    const std::uint32_t groupsX = (pairCount + 7u) / 8u;
    const std::uint32_t groupsY = (rows + 7u) / 8u;
    Require(64u <= context.limits.maxComputeWorkGroupInvocations && groupsX <= context.limits.maxComputeWorkGroupCount[0] && groupsY <= context.limits.maxComputeWorkGroupCount[1], "a depth conversion exceeds the device's dispatch limits");
    registerValidation([fault] {
        fault->Invalidate();
        std::uint32_t failed = 0;
        std::memcpy(&failed, fault->Bytes().data(), sizeof(failed));
        if (failed != 0) throw std::runtime_error("AGC graphics: a nonfinite D32 depth value cannot be converted to D16");
    });
    bind(pass, commands, std::array{InternalBinding::Storage(source, sourceDescriptorOffset, sourceRange), InternalBinding::Storage(destination, destinationDescriptorOffset, destinationRange), InternalBinding::Storage(fault->Handle(), 0, 4)});
    const std::array<std::uint32_t, 8> push{static_cast<std::uint32_t>(sourceBase), static_cast<std::uint32_t>(destinationBase), pairCount, rows, sourceWordsPerRow, destinationWordsPerRow, width, mode};
    RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    pass.Dispatch(commands, std::as_bytes(std::span(push)), groupsX, groupsY, 1);
    RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT);
}

std::uint32_t TextureDetiler::CmaskErrors() {
    if (passes->cmaskErrors == nullptr) return 0;
    std::uint32_t codes = 0;
    std::memcpy(&codes, passes->cmaskErrors->Bytes().data(), sizeof(codes));
    return codes;
}

void TextureDetiler::DispatchCmaskClear(VkCommandBuffer commands, VkBuffer cmask, std::uint64_t cmaskOffset, std::size_t cmaskBytes, VkImageView view, std::uint32_t width, std::uint32_t height, std::uint32_t elementBytes, const std::array<std::uint32_t, 2>& clearWords, bool write) {
    Require(commands != VK_NULL_HANDLE && cmask != VK_NULL_HANDLE && view != VK_NULL_HANDLE, "a CMASK clear needs a command buffer, the CMASK buffer and the target view");
    Require(elementBytes == 1 || elementBytes == 2 || elementBytes == 4 || elementBytes == 8, "a CMASK clear of this element size is not modeled");
    Require(cmaskOffset % 4 == 0 && cmaskBytes % 4 == 0 && cmaskBytes != 0, "a CMASK clear needs a word-aligned CMASK");
    const auto& pass = PassFor(passes->cmaskClear, context, {"CMASK clear", CMASK_CLEAR_MSL, {8, 8, 1}, BufferPairAndImage, 7u * sizeof(std::uint32_t), {}});
    if (passes->cmaskErrors == nullptr) {
        auto errors = std::make_unique<Buffer>(context, 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        std::memset(errors->Bytes().data(), 0, 4);
        passes->cmaskErrors = std::move(errors);
    }
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const auto descriptorOffset = cmaskOffset - cmaskOffset % alignment;
    const auto base = cmaskOffset - descriptorOffset;
    const auto barrier = [&](VkPipelineStageFlags source, VkPipelineStageFlags destination, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess) {
        VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        memory.srcAccessMask = sourceAccess;
        memory.dstAccessMask = destinationAccess;
        PipelineBarrier(context, commands, source, destination, std::span<const VkMemoryBarrier>(&memory, 1), {});
    };
    constexpr VkAccessFlags anyWrite = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
    constexpr VkAccessFlags anyAccess = anyWrite | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_HOST_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, anyWrite, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    bind(pass, commands, std::array{InternalBinding::Storage(cmask, descriptorOffset, base + cmaskBytes), InternalBinding::Storage(passes->cmaskErrors->Handle(), 0, 4), InternalBinding::StorageTexture(view)});
    const std::uint32_t mask = elementBytes >= 4 ? 0xffffffffu : (1u << (elementBytes * 8u)) - 1u;
    const std::array<std::uint32_t, 7> push{static_cast<std::uint32_t>(base), width, height, (width + 1023u) / 1024u, clearWords[0] & mask, elementBytes == 8 ? clearWords[1] : 0u, write ? 1u : 0u};
    pass.Dispatch(commands, std::as_bytes(std::span(push)), (width + 7u) / 8u, (height + 7u) / 8u, 1);
    barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, anyAccess);
    FillBuffer(context, commands, cmask, cmaskOffset, cmaskBytes, 0xffffffffu);
    barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, anyAccess);
}

void TextureDetiler::DispatchHtileCheck(VkCommandBuffer commands, VkBuffer htile, std::uint64_t htileOffset, std::size_t htileBytes, bool stencilInHtile, VkBuffer check) {
    Require(commands != VK_NULL_HANDLE && htile != VK_NULL_HANDLE && check != VK_NULL_HANDLE, "an HTILE clear check needs a command buffer, the HTILE buffer and the check buffer");
    Require(htileOffset % 4 == 0 && htileBytes % 4 == 0 && htileBytes != 0, "an HTILE clear check needs word-aligned HTILE");
    const auto& pass = PassFor(passes->htileCheck, context, {"HTILE clear check", HTILE_CLEAR_CHECK_MSL, {64, 1, 1}, BufferPair, 4u * sizeof(std::uint32_t), {}});
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const auto descriptorOffset = htileOffset - htileOffset % alignment;
    const auto base = htileOffset - descriptorOffset;
    const auto barrier = [&](VkPipelineStageFlags source, VkPipelineStageFlags destination, VkAccessFlags sourceAccess, VkAccessFlags destinationAccess) {
        VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        memory.srcAccessMask = sourceAccess;
        memory.dstAccessMask = destinationAccess;
        PipelineBarrier(context, commands, source, destination, std::span<const VkMemoryBarrier>(&memory, 1), {});
    };
    constexpr VkAccessFlags anyWrite = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
    constexpr VkAccessFlags anyAccess = anyWrite | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_HOST_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
    barrier(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT | anyWrite, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    bind(pass, commands, std::array{InternalBinding::Storage(htile, descriptorOffset, base + htileBytes), InternalBinding::Storage(check, 0, HtileCheckBytes)});
    const auto words = static_cast<std::uint32_t>(htileBytes / 4u);
    const auto groups = (words + 63u) / 64u;
    for (std::uint32_t expand = 0; expand < 2u; ++expand) {
        const std::array<std::uint32_t, 4> push{static_cast<std::uint32_t>(base / 4u), words, stencilInHtile ? 1u : 0u, expand};
        pass.Dispatch(commands, std::as_bytes(std::span(push)), groups, 1, 1);
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, expand == 0u ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT, expand == 0u ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : anyAccess);
    }
}

void TextureDetiler::DispatchImage(VkCommandBuffer commands, TextureTileMode tileMode, std::uint32_t elementBytes, VkBuffer tiled, std::uint64_t tiledOffset, VkImageView view, const TileMipLayout& layout, bool retile, std::uint32_t slice, const DetileWindow& window) {
    Require(!(window.singleBlocks && retile), "single-block expansion applies to detiling only");
    Require(commands != VK_NULL_HANDLE, "texture detiling requires an active command buffer");
    Require(window.rangeBegin < window.rangeEnd && window.tiledBase <= window.rangeBegin, "texture detiling window is empty");
    Require(tiled != VK_NULL_HANDLE && view != VK_NULL_HANDLE, "texture detiling requires a tiled buffer and an image view");
    Require(ImageElementFormat(elementBytes) != VK_FORMAT_UNDEFINED, "unsupported element size for texture detiling through an image");
    std::uint32_t columnEnd = 0, rowEnd = 0;
    checkWindow(layout, window, columnEnd, rowEnd);
    const auto& pass = detilePass(MipTileMode(tileMode, layout), elementBytes, retile, false, true);
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const auto descriptorOffset = tiledOffset - tiledOffset % alignment;
    const auto base = tiledOffset - descriptorOffset;
    Require(base <= UINT32_MAX, "texture detiling buffer offset exceeds addressable range");
    const std::uint64_t tiledBytes = window.rangeEnd == 0xffffffffu ? layout.tiledSize : std::min<std::uint64_t>(layout.tiledSize, window.rangeEnd) - window.tiledBase;
    const auto range = (base + tiledBytes + 3) / 4 * 4;
    if (range > context.limits.maxStorageBufferRange) {
        const auto bands = OversizedBands(context, tileMode, elementBytes, layout, false, false, window);
        for (const auto& band : bands) DispatchImage(commands, tileMode, elementBytes, tiled, tiledOffset + band.tiledBase, view, layout, retile, slice, band);
        if (!bands.empty()) return;
    }
    Require(range <= context.limits.maxStorageBufferRange, "texture detiling buffer range exceeds device limits");
    bind(pass, commands, std::array{InternalBinding::Storage(tiled, descriptorOffset, range), InternalBinding::StorageTexture(view)});
    Push push{};
    push.srcBase = static_cast<std::uint32_t>(retile ? 0 : base);
    push.dstBase = static_cast<std::uint32_t>(retile ? base : 0);
    push.width = layout.width;
    push.height = layout.height;
    push.pitchBytes = layout.pitchBytes;
    push.blocksPerRow = layout.blocksPerRow;
    push.tail = layout.tail ? 1u : 0u;
    push.tailX = layout.tailX;
    push.tailY = layout.tailY;
    push.elementBytes = elementBytes;
    push.slice = slice;
    push.rangeBegin = window.rangeBegin;
    push.rangeEnd = window.rangeEnd;
    push.tiledBase = window.tiledBase;
    push.linearBase = 0;
    push.columnBegin = window.columnBegin;
    push.rowBegin = window.rowBegin;
    push.pipeBankXor = window.pipeBankXor ^ layerBankXor(tileMode, elementBytes, layout, slice);
    push.splitStride = layout.gcnSplitStride;
    push.singlePhase = SinglePhase(window, base, retile);
    const auto groupsX = (columnEnd - window.columnBegin + 7u) / 8u;
    const auto groupsY = (rowEnd - window.rowBegin + 7u) / 8u;
    pass.Dispatch(commands, std::as_bytes(std::span(&push, 1)), groupsX, groupsY, 1);
}

void TextureDetiler::DispatchBc1Decode(VkCommandBuffer commands, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, const TileMipLayout& layout) {
    Require(commands != VK_NULL_HANDLE && source != VK_NULL_HANDLE && destination != VK_NULL_HANDLE, "BC1 decode needs a command buffer and both buffers");
    Require(sourceOffset % 4u == 0u && destinationOffset % 4u == 0u, "BC1 decode needs word-aligned buffers");
    const auto pitch = static_cast<std::uint64_t>(layout.pitchBytes);
    const auto decodedPitch = pitch * 8u;
    const auto alignment = std::max<VkDeviceSize>(context.limits.minStorageBufferOffsetAlignment, 4);
    const auto range = context.limits.maxStorageBufferRange;
    Require(pitch % 8u == 0 && layout.width != 0 && layout.width <= pitch / 8u && layout.height != 0, "BC1 decode needs a valid block layout");
    Require(decodedPitch + alignment - 1u <= range, "a decoded BC1 block row exceeds the device's storage buffer range");
    const auto maxRows = static_cast<std::uint32_t>(std::min<VkDeviceSize>((range - alignment + 1u) / decodedPitch, context.limits.maxComputeWorkGroupCount[1]));

    const auto& pass = PassFor(passes->bc1Decode, context, {"BC1 decode", BC1_DECODE_MSL, {64, 1, 1}, BufferPair, 4u * sizeof(std::uint32_t), {}});
    for (std::uint32_t row = 0; row < layout.height;) {
        const auto rows = std::min(layout.height - row, maxRows);
        const auto src = sourceOffset + row * pitch;
        const auto dst = destinationOffset + row * decodedPitch;
        bind(pass, commands, std::array{InternalBinding::Storage(source, src - src % alignment, src % alignment + rows * pitch), InternalBinding::Storage(destination, dst - dst % alignment, dst % alignment + rows * decodedPitch)});
        const std::array<std::uint32_t, 4> push{static_cast<std::uint32_t>(src % alignment), static_cast<std::uint32_t>(dst % alignment), layout.width, layout.pitchBytes / 8u};
        pass.Dispatch(commands, std::as_bytes(std::span(push)), (layout.width + 63u) / 64u, rows, 1);
        row += rows;
    }
}

}
