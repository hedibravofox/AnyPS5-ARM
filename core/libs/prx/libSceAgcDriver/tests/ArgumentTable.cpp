#include "ArgumentTableAbi.hpp"
#include "ArgumentTablePrograms.hpp"
#include "CacheKey.hpp"
#include "MslText.hpp"
#include "Optimization/BindingAllocator.hpp"
#include "PipelineSpecialization.hpp"
#include "Recompiler.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ShaderRecompiler;
using namespace ArgumentTablePrograms;
using ArgumentTableAbi::Head;

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

bool Refused(const std::function<void()>& action) {
    try {
        action();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

IrBindingLayout FullLayout(std::uint32_t extraBuffers = 0u) {
    IrBindingLayout layout;
    const auto add = [&](std::uint32_t kind, std::uint32_t count) {
        IrDescriptorBinding binding{static_cast<DescriptorBindingKind>(kind), std::vector<std::uint32_t>(count)};
        std::iota(binding.resources.begin(), binding.resources.end(), 0u);
        layout.descriptors.push_back(std::move(binding));
    };
    add(static_cast<std::uint32_t>(RuntimeAbi::Binding::Samplers), RuntimeAbi::SamplerHeapCapacity);
    for (auto kind = RuntimeAbi::FirstImageBinding; kind < static_cast<std::uint32_t>(RuntimeAbi::Binding::Samplers); ++kind) add(kind, RuntimeAbi::HeapCapacity(static_cast<RuntimeAbi::Binding>(kind)));
    add(static_cast<std::uint32_t>(RuntimeAbi::Binding::Buffers), RuntimeAbi::BufferCapacity + extraBuffers);
    add(static_cast<std::uint32_t>(RuntimeAbi::Binding::ShaderData), 1u);
    return layout;
}

std::uint32_t StrideOf(std::uint32_t binding) {
    return binding % static_cast<std::uint32_t>(RuntimeAbi::Binding::Count) == static_cast<std::uint32_t>(RuntimeAbi::Binding::Buffers) ? ArgumentTableAbi::AddressBytes : ArgumentTableAbi::HandleBytes;
}

void CheckRanges(const ArgumentTableAbi::Layout& table, const std::string& name) {
    auto end = ArgumentTableAbi::HeadBytes;
    for (const auto& kind : table.kinds) {
        Check(kind.offset == end && kind.offset % ArgumentTableAbi::SlotBytes == 0u, name + ": binding " + std::to_string(kind.binding) + " does not follow the one before it");
        end += kind.count * StrideOf(kind.binding);
    }
    Check(end == table.bytes, name + ": the table's size is not the end of its last kind");
}

void CheckLayout() {
    for (const auto stage : {IrShaderStage::Compute, IrShaderStage::Vertex, IrShaderStage::Pixel, IrShaderStage::TessellationControl, IrShaderStage::TessellationEvaluation}) {
        const auto table = ArgumentTableLayoutFor(FullLayout(), stage);
        Check(table.bytes == ArgumentTableAbi::MaxBytes && table.kinds.size() == RuntimeAbi::ImageBindingCount + 2u, "a stage with every resource does not fill the largest table");
        Check(table.kinds.front().binding == NativeBinding(stage, DescriptorBindingKind::Buffers) && table.kinds.back().binding == NativeBinding(stage, DescriptorBindingKind::Samplers), "the table does not start with the buffers and end with the samplers");
        CheckRanges(table, "the largest table");
    }
    const auto empty = ArgumentTableLayoutFor({}, IrShaderStage::Compute);
    Check(empty.bytes == ArgumentTableAbi::HeadBytes && empty.kinds.empty(), "a stage without resources does not have the bare head");
    Check(Refused([] { static_cast<void>(ArgumentTableLayoutFor(FullLayout(1u), IrShaderStage::Compute)); }), "a table over its capacity is accepted");
}

void CheckModuleWords() {
    MslProgram program{"kernel void fill() {}\n", "fill", {4u, 2u, 1u}, {}};
    program.appends.push_back({2, 4, {{0, 0, 0}, {1, 0, 0}}});
    const auto plain = PackMslModuleWords(program);
    Check(!MslModuleArgumentTable(plain) && (plain[8] & MslModuleArgumentTableFlag) == 0u, "a module without an argument table reports one");
    program.argumentTable = ArgumentTableLayoutFor(FullLayout(), IrShaderStage::Pixel);
    const auto words = PackMslModuleWords(program);
    auto start = std::vector<std::uint32_t>(words.begin(), words.begin() + static_cast<std::ptrdiff_t>(plain.size()));
    start[8] &= ~MslModuleArgumentTableFlag;
    Check(start == plain, "an argument table changes the words of the module before it");
    const auto unpacked = UnpackMslModuleWords(words);
    Check(unpacked.argumentTable == program.argumentTable && unpacked.appends == program.appends && unpacked.source == program.source, "a module with an argument table does not unpack as it was packed");
    const std::array<PipelineSpecializationConstant, 1> constants{{{0u, 1u}}};
    Check(MslModuleArgumentTable(SpecializeMslModule(words, constants)) == program.argumentTable, "specialization drops the argument table");
    program.argumentTable = ArgumentTableAbi::Layout{};
    Check(MslModuleArgumentTable(PackMslModuleWords(program)) == ArgumentTableAbi::Layout{}, "a table with only its head does not unpack as it was packed");
    auto truncated = words;
    truncated.pop_back();
    Check(Refused([&] { static_cast<void>(UnpackMslModuleWords(truncated)); }), "a module with a truncated argument table is read");
    auto overlong = words;
    overlong.insert(overlong.end(), 3u, 0u);
    Check(Refused([&] { static_cast<void>(UnpackMslModuleWords(overlong)); }), "a module with words after its argument table is read");
}

struct Forms {
    RecompileResult result;
    std::string source;
    ArgumentTableAbi::Layout table;
};

Forms CheckForms(RecompileRequest request, const std::string& name) {
    const auto old = Recompile(request);
    const auto oldSource = MslSource(old, name);
    Check(!MslModuleArgumentTable(old.msl.Words()) && CountText(oldSource, "#define APS5_SLOT_0_") == 0u, name + ": the form without a table names its slots itself");
    std::vector<std::uint64_t> oldKey, newKey;
    RecompileCacheKey::BuildInterface(request, oldKey);
    request.target.argumentTable = true;
    RecompileCacheKey::BuildInterface(request, newKey);
    Check(oldKey != newKey, name + ": both forms share one cache key");
    Forms forms{Recompile(request), {}, {}};
    forms.source = MslSource(forms.result, name);
    const auto table = MslModuleArgumentTable(forms.result.msl.Words());
    Check(table.has_value(), name + ": the module does not carry its table");
    forms.table = *table;
    CheckRanges(forms.table, name);
    const std::size_t uses = CountText(oldSource, "& aps5_set0 [[buffer(") + CountText(oldSource, "& aps5_merges [[buffer(") + CountText(oldSource, "& aps5_set1 [[buffer(") + CountText(oldSource, "& aps5_set3 [[buffer(") == 0u ? 0u : 1u;
    Check(CountText(forms.source, "    device uint* slot [[id(0)]] [" + std::to_string(forms.table.bytes / ArgumentTableAbi::SlotBytes) + "];\n") == uses, name + ": the text does not declare the whole table");
    Check(CountText(forms.source, "constant aps5_set0_slots& aps5_set0 [[buffer(0)]]") + CountText(forms.source, "constant aps5_merge_slots& aps5_merges [[buffer(0)]]") == uses && CountText(forms.source, "[[buffer(1)]]") == 0u && CountText(forms.source, "[[buffer(3)]]") == 0u, name + ": the function does not take its table at buffer 0 alone");
    Check(CountText(forms.source, "APS5_SIZE_SLOT_") == 0u, name + ": the text still reads the size buffer");
    Check(old.bindings.size() == forms.result.bindings.size(), name + ": the two forms bind different resources");
    for (std::size_t index = 0; index < old.bindings.size(); ++index) {
        const auto& before = old.bindings[index];
        const auto& binding = forms.result.bindings[index];
        const auto label = name + ": binding " + std::to_string(binding.binding);
        Check(before.binding == binding.binding && before.count == binding.count && before.tableOffset == binding.tableOffset && before.tableStride == binding.tableStride && before.tableElements == binding.tableElements, label + " has another place without the table");
        const auto range = std::ranges::find(forms.table.kinds, binding.binding, &ArgumentTableAbi::KindRange::binding);
        if (range == forms.table.kinds.end()) {
            Check(binding.tableOffset < ArgumentTableAbi::HeadBytes && binding.tableOffset % ArgumentTableAbi::AddressBytes == 0u && binding.tableStride == ArgumentTableAbi::AddressBytes && binding.tableElements == 0u, label + " is no entry of the head");
        } else {
            const bool buffers = binding.role == DescriptorRole::GuestBuffers;
            Check(binding.tableOffset == range->offset && binding.tableStride == StrideOf(binding.binding), label + " does not start where its kind starts");
            Check(buffers ? binding.tableElements == 0u : static_cast<std::uint32_t>(std::popcount(binding.tableElements)) == binding.count, label + " does not name each of its elements once");
            Check(std::bit_width(binding.tableElements) <= range->count && binding.count <= range->count, label + " has an element outside of its kind");
        }
        const auto define = "#define APS5_SLOT_0_" + std::to_string(binding.binding) + " ";
        if (forms.source.find(define) != std::string::npos) Check(forms.source.find(define + std::to_string(binding.tableOffset / ArgumentTableAbi::SlotBytes) + "u\n") != std::string::npos, label + " is read at another place than the driver writes");
    }
    for (const auto& constant : forms.result.specialization) Check(!PipelineSpecialization::IsDescriptorPlace(constant.id), name + ": a specialization constant still names a descriptor's place");
    return forms;
}

std::string HeadSlot(Head head) {
    return "aps5_set0.slot[" + std::to_string(ArgumentTableAbi::HeadOffset(head) / ArgumentTableAbi::SlotBytes) + "u]";
}

void CheckBuffer() {
    constexpr std::array<std::uint32_t, 8> code{0x34040082u, 0x7e020281u, 0xe0c85000u, 0x80000102u, 0xbf8c3f70u, 0xe0701000u, 0x80000102u, 0xbf810000u};
    const auto forms = CheckForms(ComputeRequest(code, Buffer, 0u), "a buffer program");
    Check(forms.table.kinds == std::vector<ArgumentTableAbi::KindRange>{{0u, ArgumentTableAbi::HeadBytes, 1u}}, "a buffer program does not have one buffer after its head");
}

void CheckImages() {
    const ImageProgram program;
    const auto forms = CheckForms(program.Request(), "an image program");
    const auto& kinds = forms.table.kinds;
    const auto images = [&](std::uint32_t first, std::uint32_t last) { return std::ranges::count_if(kinds, [&](const auto& kind) { return kind.binding >= first && kind.binding < last && kind.count == 1u; }); };
    constexpr auto samplers = static_cast<std::uint32_t>(RuntimeAbi::Binding::Samplers);
    const auto sampled = images(RuntimeAbi::FirstImageBinding, RuntimeAbi::FirstStorageImageBinding);
    const auto stored = images(RuntimeAbi::FirstStorageImageBinding, samplers);
    Check(std::ranges::is_sorted(kinds, {}, &ArgumentTableAbi::KindRange::binding) && kinds.front().binding == 0u && kinds.back().binding == samplers, "an image program does not have its buffer, sampled images, storage images and samplers in this order");
    Check(sampled > 0 && stored > 0 && kinds.size() == static_cast<std::size_t>(sampled + stored) + 2u, "an image program does not have one element for each kind its two images can take");
    Check(CountText(forms.source, "struct aps5_image_0_") >= 3u, "an image program does not declare a type for each image and sampler kind it reads");
}

void CheckDeviceLds() {
    constexpr std::array<std::uint32_t, 8> code{0x7e020280u, 0x7e0402c1u, 0x7e060280u, 0x7e080281u, 0xd9000000u, 0x00000201u, 0xbf8cc07fu, 0xbf810000u};
    auto request = ComputeRequest(code, {}, 16u);
    request.target.maxWorkgroupSharedMemoryBytes = 64u;
    const auto forms = CheckForms(request, "a program with its LDS in device memory");
    Check(CountText(forms.source, "device uint* const aps5_lds = " + HeadSlot(Head::WorkgroupMemory) + " + aps5_lds_group * ") == 1u, "device-memory LDS is not read through its entry of the head");
}

void CheckMesh() {
    constexpr std::array<std::uint32_t, 8> code{0x7e000208u, 0xe0300000u, 0x80030100u, 0xf8000141u, 0u, 0xf80008cfu, 0x01010101u, 0xbf810000u};
    static constexpr std::array<std::uint32_t, 16> userWords{0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0x3f000000u, 0u, 0u, 0u, Buffer[0], Buffer[1], Buffer[2], Buffer[3]};
    auto request = BaseRequest(ShaderStage::Mesh, code, userWords);
    request.context.vertex = ShaderVertexStageInfo{};
    request.target.meshAsCompute = true;
    request.layout.pushConstantSizeBytes = MeshDrawPushOffsetBytes;
    request.graphics = GraphicsCompileContext{0u, {}, MeshConfiguration{4u, 1u, 3u, 3u, 1u, 64u, 128u, 0u, 4u}, std::nullopt, {}};
    const auto forms = CheckForms(request, "a mesh program");
    const auto placed = [](const std::string& source) {
        for (std::uint32_t slot = 0; slot < ArgumentTableAbi::MeshRecordsSlots; ++slot) {
            if (CountText(source, "#define APS5_SLOT_2_" + std::to_string(slot) + " " + std::to_string(slot) + "u\n") != 1u) return false;
        }
        return CountText(source, "#define APS5_SLOT_2_") == ArgumentTableAbi::MeshRecordsSlots;
    };
    Check(placed(forms.source), "a mesh program does not place its records itself");
    const auto passthrough = [&](bool argumentTable) {
        auto target = request.target;
        target.argumentTable = argumentTable;
        return MslSource(BuildMeshPassthroughVertexShader(forms.result, {}, target, false), "a mesh pass-through");
    };
    Check(CountText(passthrough(false), "#define APS5_SLOT_2_") == 0u && placed(passthrough(true)), "a mesh pass-through does not place its records in the new form alone");
    Check(CountText(forms.source, "APS5_SLOT_2_") != 0u && CountText(forms.source, "aps5_records [[buffer(2)]]") == 1u && CountText(forms.source, "aps5_set0 [[buffer(0)]]") == 1u, "a mesh program does not keep its records beside its table");
}

void CheckMerge() {
    const auto forms = CheckForms(MergeRequest(), "a merging pixel program");
    Check(CountText(forms.source, "raster_order_group(0)") == 1u, "a merging pixel program does not order its merged target");
    Check(forms.table.kinds.size() == 1u && CountText(forms.source, "[[id(APS5_MERGE_SLOT_0), raster_order_group(0)]]") == 1u, "a merged target is no storage image element of the table");
    const auto& kind = forms.table.kinds.front();
    const auto place = "#define APS5_MERGE_SLOT_0 (APS5_SLOT_0_" + std::to_string(kind.binding) + " + 0u)\n";
    Check(CountText(forms.source, place) == 1u, "a merged target is not read at its element of the table");
}

}

int main() {
    try {
        CheckLayout();
        CheckModuleWords();
        CheckBuffer();
        CheckImages();
        CheckDeviceLds();
        CheckMesh();
        CheckMerge();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "argument table: %s\n", error.what());
        return 1;
    }
    std::puts("argument table tests passed");
    return 0;
}
