#include "prx/libSceAgcDriver/Graphics/include/ImageHandles.hpp"
#include "prx/libSceAgcDriver/Graphics/include/InternalDraw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/RenderCommands.hpp"
#include "prx/libSceAgcDriver/Graphics/include/TextureDetiler.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "prx/libSceAgcDriver/Graphics/shaders/MultisampleUploadFrag_msl.h"
#include "prx/libSceAgcDriver/Graphics/shaders/PresentationPassVert_msl.h"
#include <algorithm>
#include <array>
#include <bit>
#include <limits>

namespace AgcDriver::Graphics {
namespace {

constexpr std::array bindingKinds{InternalBindingKind::StorageBuffer};

struct ColorUpload {
    ColorUpload(const Context& context, VkImage image, VkFormat format, std::uint32_t samples, std::uint32_t elementBytes)
        : context(context), drawing(context, {.name = "multisample color upload", .vertex = PRESENTATION_PASS_VERT_MSL, .fragment = MULTISAMPLE_UPLOAD_FRAG_MSL, .bindings = bindingKinds, .pushBytes = 4 * sizeof(std::uint32_t), .fragmentConstants = std::span(&elementBytes, 1), .color = format, .samples = samples, .perSample = true}) {
        VkImageViewUsageCreateInfo usage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
        usage.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.pNext = &usage;
        info.image = image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = format;
        info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        view = MakeImageView(context, info, "vkCreateImageView multisample color upload");
    }
    ~ColorUpload() { DestroyImageView(context, view); }
    ColorUpload(const ColorUpload&) = delete;
    ColorUpload& operator=(const ColorUpload&) = delete;

    Context context;
    InternalDraw drawing;
    VkImageView view = VK_NULL_HANDLE;
};

}

std::shared_ptr<void> RecordMultisampleColorUpload(const Context& context, VkCommandBuffer batchCommands, VkImage image, VkFormat format, VkExtent2D extent, std::uint32_t samples, std::uint32_t elementBytes, const Buffer& source, VkDeviceSize stride, Recorder* recorder) {
    const auto rowElements = std::uint64_t{extent.width} * samples;
    const auto elements = rowElements * extent.height;
    Require(elements <= std::numeric_limits<std::uint32_t>::max(), "multisample color upload exceeds the element limit");
    const auto bytes = elements * elementBytes;
    const auto slices = (bytes + stride - 1) / stride;
    const auto upload = std::make_shared<ColorUpload>(context, image, format, samples, elementBytes);
    const auto record = [&](CommandState& recording) {
        const auto commands = recording.Commands();
        RecordMemoryBarrier(context, commands, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_HOST_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        const Metal::PassTarget color{upload->view, format, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE};
        RecordBeginPass(context, commands, {.width = extent.width, .height = extent.height, .samples = samples, .colors = std::span(&color, 1)});
        upload->drawing.BindPipeline(context, recording);
        recording.SetViewport(context, {0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f});
        for (std::uint64_t i = 0; i < slices; ++i) {
            const auto first = i * stride / elementBytes;
            const auto count = std::min(stride / elementBytes, elements - first);
            const auto row = first / rowElements;
            const auto lastRow = (first + count + rowElements - 1) / rowElements;
            const VkRect2D rect{{0, static_cast<std::int32_t>(row)}, {extent.width, static_cast<std::uint32_t>(lastRow - row)}};
            const std::array<std::uint32_t, 4> push{extent.width, samples, static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(count)};
            recording.SetScissor(context, rect);
            const auto offset = i * stride;
            upload->drawing.BindResources(commands, std::array{InternalBinding::Storage(source.Handle(), offset, (std::min(stride, bytes - offset) + 3u) & ~VkDeviceSize{3u})});
            upload->drawing.Push(commands, std::as_bytes(std::span(push)));
            RecordDraw(context, commands, 3, 1, 0, 0);
        }
        RecordEndRenderPass(context, commands);
    };
    if (recorder != nullptr) {
        recorder->Keep(upload);
        recorder->RecordUncounted(record);
    } else {
        CommandState recording;
        recording.Begin(batchCommands, false);
        record(recording);
    }
    return upload;
}

}
