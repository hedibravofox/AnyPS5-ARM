#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_TEXTUREDETILER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_TEXTUREDETILER_HPP

#include <array>
#include <atomic>
#include <functional>
#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "prx/libSceAgcDriver/Graphics/include/GuestTextureResource.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalCompute.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureFormat.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureTiling.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace AgcDriver::Graphics {

    class Buffer;
    class Recorder;

    std::shared_ptr<void> RecordMultisampleColorUpload(const Context& context, VkCommandBuffer commands, VkImage image, VkFormat format, VkExtent2D extent, std::uint32_t samples, std::uint32_t elementBytes, const Buffer& source, VkDeviceSize stride, Recorder* recorder);

    // The part of a mip one Dispatch moves: only elements whose tiled offset (relative to the mip's
    // tiled base; the linear offset of a linear surface) lies in [rangeBegin, rangeEnd), with the
    // tiled buffer holding the mip from tiledBase and the linear buffer holding `linearBytes` of
    // it from linearBase (a window of whole rows: linearBase is a row's start, every element in
    // the range lies inside the window; 0 for the rest of the mip). The element rectangle
    // [columnBegin, columnEnd) x [rowBegin, rowEnd) (an end of 0: the mip's edge) bounds the
    // elements the range can hold: only its workgroups are dispatched, the range check stays the
    // guard. The default moves the whole mip out of whole buffers.
    struct DetileWindow {
        std::uint32_t rangeBegin = 0;
        std::uint32_t rangeEnd = 0xffffffffu;
        std::uint32_t tiledBase = 0;
        std::uint32_t linearBase = 0;
        std::uint64_t linearBytes = 0;
        std::uint32_t columnBegin = 0;
        std::uint32_t columnEnd = 0;
        std::uint32_t rowBegin = 0;
        std::uint32_t rowEnd = 0;
        std::uint32_t pipeBankXor = 0;
        bool singleBlocks = false;
        std::uint64_t singleBlockOffset = 0;
    };

    class TextureDetiler {
    public:
        explicit TextureDetiler(const Context& context);
        ~TextureDetiler();
        TextureDetiler(const TextureDetiler&) = delete;
        TextureDetiler& operator=(const TextureDetiler&) = delete;
        void DispatchBc1Decode(VkCommandBuffer commands, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, const TileMipLayout& layout);

        // Detiles `source` (tiled) into `destination` (linear), or with `retile` writes linear `source`
        // into tiled `destination`; offsets always refer to the respective buffers, and `window`
        // restricts the move to part of the mip (a partial upload or write-back, StorageTexture),
        // leaving the other elements of both buffers alone.
        void Dispatch(VkCommandBuffer commands, TextureTileMode tileMode, std::uint32_t elementBytes, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, const TileMipLayout& layout, bool retile = false, std::uint32_t slice = 0, bool thick = false, const DetileWindow& window = {});
        void DispatchImage(VkCommandBuffer commands, TextureTileMode tileMode, std::uint32_t elementBytes, VkBuffer tiled, std::uint64_t tiledOffset, VkImageView view, const TileMipLayout& layout, bool retile = false, std::uint32_t slice = 0, const DetileWindow& window = {});
        void DispatchRepack(VkCommandBuffer commands, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, std::uint64_t bytes, TextureRepack repack = TextureRepack::Float10_11_11);
        static VkFormat ImageElementFormat(std::uint32_t elementBytes);
        static bool UsesWordGroups(bool wordGroupsFaulty, std::uint32_t elementBytes, bool equation, bool retile, bool image);
        struct WordGroupProbeResult {
            std::uint32_t mismatches = 0;
            std::uint32_t compared = 0;
        };
        static WordGroupProbeResult ProbeWordGroups(const Context& context);
        void BeginBatch();
        void DispatchCmaskClear(VkCommandBuffer commands, VkBuffer cmask, std::uint64_t cmaskOffset, std::size_t cmaskBytes, VkImageView view, std::uint32_t width, std::uint32_t height, std::uint32_t elementBytes, const std::array<std::uint32_t, 2>& clearWords, bool write);
        std::uint32_t CmaskErrors();
        static constexpr VkDeviceSize HtileCheckBytes = 36;
        static constexpr VkDeviceSize HtileCheckDepthDraw = 4;
        static constexpr VkDeviceSize HtileCheckStencilDraw = 20;
        void DispatchHtileCheck(VkCommandBuffer commands, VkBuffer htile, std::uint64_t htileOffset, std::size_t htileBytes, bool stencilInHtile, VkBuffer check);
        void DispatchMultisampleReadback(VkCommandBuffer commands, VkFormat format, VkBuffer destination, std::uint64_t offset, std::uint64_t bytes, VkImageView arrayView, std::uint32_t width, std::uint32_t height, std::uint32_t layers, std::uint32_t fragments, std::uint32_t firstElement, std::uint32_t elements);
        void DispatchDepthConvert(VkCommandBuffer commands, VkBuffer source, std::uint64_t sourceOffset, VkBuffer destination, std::uint64_t destinationOffset, std::uint32_t width, std::uint32_t rows, std::uint32_t sourceRowPitchBytes, std::uint32_t destinationRowPitchBytes, VkFormat depthFormat, bool toDepth, const std::function<void(std::function<void()>)>& registerValidation);
        void BeginStandaloneBatch();
        void EndStandaloneBatch();

    private:
        friend struct TextureDetilerTestAccess;
        struct DetilePass {
            std::uint32_t key;
            bool words;
            InternalCompute pass;
        };
        struct Passes {
            std::vector<DetilePass> detile;
            std::vector<std::pair<std::uint32_t, InternalCompute>> readback;
            std::optional<InternalCompute> bc1Decode;
            std::optional<InternalCompute> repack;
            std::optional<InternalCompute> depthConvert;
            std::optional<InternalCompute> cmaskClear;
            std::optional<InternalCompute> htileCheck;
            std::unique_ptr<Buffer> cmaskErrors;
        };
        void retireToRecorders() noexcept;
        void bind(const InternalCompute& pass, VkCommandBuffer commands, std::span<const InternalBinding> bindings);
        const InternalCompute& multisampleReadbackPass(std::uint32_t elementBytes, bool depth);
        const InternalCompute& detilePass(TextureTileMode tileMode, std::uint32_t elementBytes, bool retile, bool thick, bool image = false);
        void checkWindow(const TileMipLayout& layout, const DetileWindow& window, std::uint32_t& columnEnd, std::uint32_t& rowEnd) const;

        const Context context;
        std::shared_ptr<Passes> passes;
        std::vector<std::pair<std::uint32_t, GcnTileGeometry>> gcnGeometries;
        std::uint32_t layerBankXor(TextureTileMode tileMode, std::uint32_t elementBytes, const TileMipLayout& layout, std::uint32_t layer);
        std::atomic<std::uint32_t> standaloneBatches{0};
        std::vector<std::pair<Recorder*, std::uint64_t>> recorders;
    };

}

#endif
