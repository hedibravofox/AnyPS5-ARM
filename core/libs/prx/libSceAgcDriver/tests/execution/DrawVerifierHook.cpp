#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "prx/libSceAgcDriver/Graphics/include/DrawVerifier.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Recorder.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Resources.hpp"
#include "DepthFastClearHarness.hpp"
#include "VulkanTestDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>

namespace AgcDriver {

struct VulkanDeviceTestAccess {
    static Graphics::Context ContextOf(const VulkanDevice& device) { return device.graphicsContext(); }
};

}

namespace {

using namespace AgcDriver::Graphics;
using DepthFastClearHarness::Compile;
using DepthFastClearHarness::Height;
using DepthFastClearHarness::Triangles;
using DepthFastClearHarness::Width;
using ShaderRecompiler::ShaderStage;

constexpr std::size_t TargetBytes = std::size_t{Width} * Height * 4u;
constexpr std::size_t SurfaceBytes = 65536;
constexpr std::uint32_t PipelineTexel = 0xffffffffu;
constexpr std::uint32_t TwinTexel = 0x00ffffffu;

class Surface {
public:
    std::span<std::byte> Bytes() {
        void* pointer = storage.data();
        std::size_t space = storage.size();
        auto* aligned = static_cast<std::byte*>(std::align(SurfaceBytes, SurfaceBytes, pointer, space));
        if (aligned == nullptr) throw std::runtime_error("draw verifier hook: cannot align the surface backing");
        return {aligned, SurfaceBytes};
    }

private:
    std::array<std::byte, SurfaceBytes * 2> storage{};
};

Surface ColorA{};
Surface ColorB{};
constexpr int CountedDraws = 130;

struct Copies {
    VkImage image = VK_NULL_HANDLE;
    VkImageSubresourceRange range{};
    std::shared_ptr<Buffer> pre;
    std::shared_ptr<Buffer> first;
    std::shared_ptr<Buffer> kept;
};

struct Calls {
    std::atomic<int> twins{0};
    std::atomic<int> before{0};
    std::atomic<int> between{0};
    std::atomic<int> after{0};
    std::atomic<int> skipped{0};
    std::atomic<int> completed{0};
    std::atomic<int> runs{1};
    std::atomic<bool> full{false};
    std::shared_ptr<Copies> last;
};

Calls calls;

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("draw verifier hook: " + what);
}

void Barrier(const Context& context, VkCommandBuffer commands) {
    const VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    context.Function<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

VkBufferImageCopy Region(const Copies& copies, const VkExtent2D extent) {
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, copies.range.baseMipLevel, copies.range.baseArrayLayer, 1};
    region.imageExtent = {extent.width, extent.height, 1};
    return region;
}

void ToBuffer(const VerifiedDraw& draw, VerifiedRecording& recording, const Copies& copies, const Buffer& buffer) {
    const auto commands = recording.Commands();
    Barrier(draw.context, commands);
    const auto region = Region(copies, draw.extent);
    draw.context.Function<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(commands, copies.image, VK_IMAGE_LAYOUT_GENERAL, buffer.Handle(), 1, &region);
    Barrier(draw.context, commands);
}

std::shared_ptr<Buffer> MakeBuffer(const VerifiedDraw& draw, VerifiedRecording& recording) {
    auto buffer = std::make_shared<Buffer>(draw.context, TargetBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    recording.Keep(buffer);
    return buffer;
}

VkPipeline Twin(const Context& context, VkPipelineCache cache, const VkGraphicsPipelineCreateInfo& info, std::span<const CompiledShader>, VkShaderStageFlags) {
    Expect(info.pColorBlendState != nullptr && info.pColorBlendState->attachmentCount == 1, "the twin's pipeline does not have one color attachment");
    auto attachment = info.pColorBlendState->pAttachments[0];
    attachment.blendEnable = VK_TRUE;
    attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    attachment.colorBlendOp = VK_BLEND_OP_ADD;
    attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    attachment.alphaBlendOp = VK_BLEND_OP_ADD;
    auto blend = *info.pColorBlendState;
    blend.pAttachments = &attachment;
    auto twinInfo = info;
    twinInfo.pColorBlendState = &blend;
    VkPipeline pipeline = VK_NULL_HANDLE;
    Check(context.Function<PFN_vkCreateGraphicsPipelines>("vkCreateGraphicsPipelines")(context.device, cache, 1, &twinInfo, nullptr, &pipeline), "vkCreateGraphicsPipelines twin");
    ++calls.twins;
    return pipeline;
}

bool Before(VerifiedDraw& draw, VerifiedRecording& recording) {
    ++calls.before;
    Expect(draw.attachments.size() == 1, "the verified draw has " + std::to_string(draw.attachments.size()) + " attachments, not its one color target");
    Expect(draw.depthFormat == VK_FORMAT_UNDEFINED && draw.layers == 1 && draw.samples == 1, "the verified draw's depth format, layers or samples differ from the draw's");
    Expect(draw.extent.width == Width && draw.extent.height == Height, "the verified draw's extent differs from the draw's");
    Expect(draw.variants.size() == 2, "the verified draw does not name its two programs");
    auto copies = std::make_shared<Copies>();
    AgcDriver::Metal::ViewImage found;
    Expect(AgcDriver::Metal::VulkanOnMetalViewImage(draw.attachments.front(), found), "the color attachment's view has no image");
    Expect(found.extent.width >= Width && found.extent.height >= Height && found.samples == 1, "the color attachment's image is smaller than the target or multisampled");
    copies->image = found.image;
    copies->range = found.range;
    copies->pre = MakeBuffer(draw, recording);
    copies->first = MakeBuffer(draw, recording);
    copies->kept = MakeBuffer(draw, recording);
    ToBuffer(draw, recording, *copies, *copies->pre);
    draw.state = copies;
    calls.last = copies;
    draw.runs = static_cast<std::uint32_t>(calls.runs.load());
    return true;
}

void Between(VerifiedDraw& draw, VerifiedRecording& recording) {
    ++calls.between;
    Expect(calls.between <= calls.before * calls.runs, "between ran without a before");
    auto& copies = *static_cast<Copies*>(draw.state.get());
    ToBuffer(draw, recording, copies, *copies.first);
    const auto commands = recording.Commands();
    const auto region = Region(copies, draw.extent);
    draw.context.Function<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(commands, copies.pre->Handle(), copies.image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
    Barrier(draw.context, commands);
}

void After(VerifiedDraw& draw, VerifiedRecording& recording) {
    ++calls.after;
    Expect(calls.between == calls.after * calls.runs, "after ran without a between");
    auto& copies = *static_cast<Copies*>(draw.state.get());
    ToBuffer(draw, recording, copies, *copies.kept);
    recording.OnComplete([] { ++calls.completed; });
}

void Skipped(const char*) {
    ++calls.skipped;
}

bool Full() {
    return calls.full;
}

constexpr DrawVerifier Verifier{&Twin, &Before, &Between, &After, &Skipped, &Full};

void Draw(const Context& context, AgcDriver::VulkanDevice& device, const DepthFastClearHarness::Shaders& compiled, Surface& surface) {
    const auto pixels = surface.Bytes();
    const std::array<CompiledShader, 2> shaders{{
        {ShaderStage::Vertex, &compiled.vertex, 0},
        {ShaderStage::Fragment, &compiled.pixel, PixelPushOffset(compiled.vertexPush, device.Target())}
    }};
    State state{};
    state.stages = {ShaderPath::Vertex, 0u, 32u, 32u, std::nullopt, std::nullopt};
    state.color = {reinterpret_cast<std::uintptr_t>(pixels.data()), {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, pixels.size(), 0xe4u};
    state.color.surfaceAddress = state.color.address;
    state.color.surfaceExtent = state.color.extent;
    state.color.tileMode = ColorTileMode::RenderTarget;
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    state.blendConstants = {};
    const AgcDriver::Pm4::DrawParameters draw{0, static_cast<std::uint32_t>(Triangles().size()), 0, 1, 0, false};
    AgcDriver::Graphics::Draw(context, state, draw, shaders);
}

bool Filled(Buffer& buffer, std::uint32_t value) {
    buffer.Invalidate();
    const auto bytes = buffer.Bytes().first(TargetBytes);
    for (std::size_t at = 0; at < bytes.size(); at += sizeof(value)) {
        std::uint32_t texel = 0;
        std::memcpy(&texel, bytes.data() + at, sizeof(texel));
        if (texel != value) return false;
    }
    return true;
}

}

int main() {
    try {
        InstallDrawVerifier(&Verifier);
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        struct ReleaseCopies {
            ~ReleaseCopies() { calls.last.reset(); }
        } releaseCopies;
        const auto context = AgcDriver::VulkanDeviceTestAccess::ContextOf(*device);
        const auto shaders = Compile(*device);
        device->WaitIdle();
        std::lock_guard gpu(AgcDriver::GuestMemory::GpuMutex());
        if (std::getenv("APS5_SYNC_DRAWS") != nullptr) {
            Draw(context, *device, shaders, ColorA);
            Expect(calls.skipped == 0, "the draw in its own batch was skipped");
            Expect(calls.before == 1 && calls.between == 1 && calls.after == 1, "the draw in its own batch ran before " + std::to_string(calls.before) + ", between " + std::to_string(calls.between) + " and after " + std::to_string(calls.after) + " times, not once each");
            const auto alone = std::move(calls.last);
            Expect(Filled(*alone->first, PipelineTexel), "the first run did not draw with the pipeline itself");
            Expect(Filled(*alone->kept, TwinTexel), "the result that stays is not the twin's");
            Expect(calls.completed == 1, "the completion of a draw in its own batch ran " + std::to_string(calls.completed) + " times, not once");
            InstallDrawVerifier(nullptr);
            std::puts("draw verifier hook tests passed for a draw in its own batch");
            return 0;
        }
        Recorder recorder(context);
        recorder.Activate();
        Draw(context, *device, shaders, ColorA);
        recorder.Submit();
        recorder.Sync();
        Expect(calls.twins >= 1, "no twin pipeline was built");
        Expect(calls.skipped == 0, "the plain draw was skipped");
        Expect(calls.before == 1 && calls.between == 1 && calls.after == 1, "the plain draw ran before " + std::to_string(calls.before) + ", between " + std::to_string(calls.between) + " and after " + std::to_string(calls.after) + " times, not once each");
        auto copies = std::move(calls.last);
        Expect(Filled(*copies->pre, 0u), "the target before the draw is not the cleared guest bytes");
        Expect(Filled(*copies->first, PipelineTexel), "the first run did not draw with the pipeline itself");
        Expect(Filled(*copies->kept, TwinTexel), "the result that stays is not the twin's");
        InstallDrawVerifier(nullptr);
        Draw(context, *device, shaders, ColorB);
        recorder.Submit();
        recorder.Sync();
        Expect(calls.before == 1 && calls.after == 1, "a draw ran the verifier after it was removed");
        auto counted = context;
        counted.recorder = &recorder;
        recorder.CountSamples();
        const auto start = recorder.SamplesTotal();
        Draw(counted, *device, shaders, ColorB);
        const auto single = recorder.SamplesTotal() - start;
        Expect(single != 0u, "the draw without the verifier passed no samples");
        InstallDrawVerifier(&Verifier);
        for (const int runs : {1, 2}) {
            calls.before = calls.between = calls.after = 0;
            calls.runs = runs;
            const auto before = recorder.SamplesTotal();
            for (int draw = 0; draw < CountedDraws; ++draw) Draw(counted, *device, shaders, ColorA);
            const auto samples = recorder.SamplesTotal() - before;
            Expect(calls.before == CountedDraws && calls.between == CountedDraws * runs && calls.after == CountedDraws, "the counted draws did not run " + std::to_string(runs) + " times before the twin");
            Expect(samples == single * CountedDraws, std::to_string(CountedDraws) + " verified draws with " + std::to_string(runs) + " runs before the twin counted " + std::to_string(samples) + " samples, not " + std::to_string(single * CountedDraws));
        }
        calls.completed = 0;
        calls.full = true;
        Draw(counted, *device, shaders, ColorA);
        Expect(calls.completed == 1, "a verifier whose copies are full did not get its draw finished");
        calls.full = false;
        Draw(counted, *device, shaders, ColorA);
        Expect(calls.completed == 1, "a draw was finished although the verifier's copies are not full");
        recorder.Sync();
        calls.last.reset();
        InstallDrawVerifier(nullptr);
        std::puts("draw verifier hook tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
