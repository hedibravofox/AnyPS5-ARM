#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalMslModule.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkan.hpp"
#include "prx/libSceAgcDriver/Graphics/include/EmptySlots.hpp"
#include "MslBackend/MslEmitter.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace AgcDriver::Metal;

constexpr std::uint32_t Group = 8;
constexpr std::uint32_t Groups = 4;
constexpr std::uint32_t Written = Group * Groups;
constexpr std::uint32_t Sentinel = 0xa5a5a5a5u;

constexpr char Source[] = R"(#include <metal_stdlib>
using namespace metal;

struct Set0 {
    device uint* values [[id(0)]];
};

kernel void fill(constant Set0& set [[buffer(0)]], uint3 position [[thread_position_in_grid]]) {
    set.values[position.x] = position.x * 3u + APS5_MSL_FIXED_SUBGROUP_SIZE;
}
)";

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal msl module: " + what);
}

ShaderTranslation Shader() {
    ShaderTranslation shader;
    shader.source = Source;
    shader.entryPoint = "fill";
    shader.workgroup = {Group, 1, 1};
    return shader;
}

template<typename TCall>
bool Refused(TCall&& call) {
    try {
        call();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void ModulesPackAndUnpack() {
    const auto shader = Shader();
    const auto words = PackMslModule(shader);
    Expect(IsMslModule(words), "a packed module is not recognized");
    Expect(words[0] != 0x07230203u, "an MSL module starts like SPIR-V");
    const std::array<std::uint32_t, 5> spirv{0x07230203u, 0x00010300u, 0u, 1u, 0u};
    Expect(!IsMslModule(spirv), "a SPIR-V header is taken for an MSL module");
    Expect(!IsMslModule({}), "no words are taken for an MSL module");
    const auto unpacked = UnpackMslModule(words);
    Expect(unpacked.source == shader.source && unpacked.entryPoint == shader.entryPoint && unpacked.workgroup == shader.workgroup, "a module does not unpack as it was packed");
    auto keyed = words;
    keyed[2] ^= 0x8000u;
    const auto unkeyed = UnpackMslModule(keyed);
    Expect(unkeyed.source == shader.source && unkeyed.entryPoint == shader.entryPoint && unkeyed.workgroup == shader.workgroup, "a module whose word 2 carries the driver's module key does not unpack as it was packed");
    for (const std::size_t length : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{4}, std::size_t{5}}) {
        auto odd = shader;
        odd.source.assign(length, 'x');
        odd.entryPoint.assign(length, 'e');
        const auto again = UnpackMslModule(PackMslModule(odd));
        Expect(again.source == odd.source && again.entryPoint == odd.entryPoint, "a source of " + std::to_string(length) + " bytes does not survive");
    }
    auto shortened = words;
    shortened.pop_back();
    Expect(Refused([&] { UnpackMslModule(shortened); }), "a module with a word missing unpacks");
    auto lengthened = words;
    lengthened.push_back(0u);
    Expect(Refused([&] { UnpackMslModule(lengthened); }), "a module with a word too many unpacks");
    auto newer = words;
    newer[1] = ShaderRecompiler::MslModuleFormat + 1;
    Expect(Refused([&] { UnpackMslModule(newer); }), "a module of another format unpacks");
    Expect(Refused([&] { UnpackMslModule(spirv); }), "SPIR-V unpacks as an MSL module");
    auto unnamed = shader;
    unnamed.entryPoint.clear();
    Expect(Refused([&] { PackMslModule(unnamed); }), "a module without an entry point packs");
}

void SpecializationWritesOnlyNamedConstants() {
    const std::string source = "kernel void fill() { uint value = APS5_SPEC_12; }\n";
    const auto words = ShaderRecompiler::PackMslModuleWords({source, "fill", {Group, 1, 1}, {}});
    const std::array<ShaderRecompiler::PipelineSpecializationConstant, 3> constants{{{1u, 5u}, {12u, 7u}, {120u, 9u}}};
    const auto specialized = ShaderRecompiler::SpecializeMslModule(words, constants);
    Expect(ShaderRecompiler::UnpackMslModuleWords(specialized).source == ShaderRecompiler::MslSpecializationDefine(12u, 7u) + source, "a constant the module does not name changes its text");
    auto other = constants;
    other[0].value = 6u;
    other[2].value = 10u;
    Expect(ShaderRecompiler::SpecializeMslModule(words, other) == specialized, "two values of an unnamed constant split the module");
    other[1].value = 8u;
    Expect(ShaderRecompiler::SpecializeMslModule(words, other) != specialized, "two values of a named constant share one module");
}

void SpecializationChecksItsValues() {
    using Constant = ShaderRecompiler::PipelineSpecializationConstant;
    namespace Ids = ShaderRecompiler::PipelineSpecialization;
    const auto module = [](std::initializer_list<std::uint32_t> ids) {
        std::string source = "fragment void shade() { uint value = 0u";
        for (const auto id : ids) source += " + APS5_SPEC_" + std::to_string(id);
        return ShaderRecompiler::PackMslModuleWords({source + "; }\n", "shade", {1, 1, 1}, {}});
    };
    const auto refused = [&](std::initializer_list<std::uint32_t> ids, std::vector<Constant> constants) {
        const auto words = module(ids);
        return Refused([&] { ShaderRecompiler::SpecializeMslModule(words, constants); });
    };
    Expect(refused({12u}, {}), "a module without one of its values is accepted");
    Expect(!refused({12u}, {{12u, 1u}}), "a module with all its values is refused");
    Expect(refused({12u}, {{12u, 1u}, {12u, 1u}}), "a value supplied twice is accepted");
    Expect(!refused({Ids::StorePages, Ids::WorkgroupOffsetBase, Ids::AtomicLockTableBase, Ids::MeshLayerBase}, {}), "values that come with the pipeline are asked for too early");
    Expect(refused({}, {{Ids::StorePages, 1u}}) && refused({}, {{Ids::AtomicLockTableBase, 1u}}), "a value that comes with the pipeline is accepted too early");
    const auto packing = static_cast<std::uint32_t>(ShaderRecompiler::ColorExportPacking::UintMask10_10_10_2);
    Expect(!refused({}, {{Ids::ExportPackingBase + 7u, packing}}) && refused({}, {{Ids::ExportPackingBase + 7u, packing + 1u}}), "an unknown export packing is accepted");
    Expect(!refused({}, {{Ids::DualSourceBlend, 1u}}) && refused({}, {{Ids::DualSourceBlend, 2u}}), "an unknown dual-source blend flag is accepted");
    Expect(!refused({}, {{Ids::ReversedBlend, 0x101u}}) && refused({}, {{Ids::ReversedBlend, 0x100u}}) && refused({}, {{Ids::ReversedBlend, 3u}}), "an unknown reversed-order blend is accepted");
    const std::array<Constant, 2> layers{{{Ids::MeshLayerBase, 0u}, {Ids::MeshLayerCount, 0xffffffffu}}};
    const auto layered = module({Ids::MeshLayerBase});
    Expect(ShaderRecompiler::SpecializeMslModule(layered, layers) == layered, "the first layer of a window is fixed before the pipeline names it");
    Expect(ShaderRecompiler::MslPipelineConstants(ShaderRecompiler::UnpackMslModuleWords(layered).source) == std::vector<std::uint32_t>{Ids::MeshLayerBase}, "the text's pipeline constants are not listed");
    Expect(ShaderRecompiler::MslNamesAtomicLockTable("APS5_SPEC_" + std::to_string(ShaderRecompiler::PipelineSpecialization::AtomicLockTableBase)), "a text that names the atomic lock table was not recognised");
    Expect(!ShaderRecompiler::MslNamesAtomicLockTable("APS5_SPEC_" + std::to_string(ShaderRecompiler::PipelineSpecialization::MeshLayerBase)), "a text without the atomic lock table was taken for one that names it");
}

void IdentityComesFromTheText() {
    ShaderRecompiler::RecompileResult first;
    first.msl = ShaderRecompiler::PackMslModuleWords({Source, "fill", {Group, 1, 1}, {}});
    first.spirv = std::vector<std::uint32_t>{0x07230203u, 1u, 2u, 3u, 4u};
    auto second = first;
    second.spirv = std::vector<std::uint32_t>{0x07230203u, 1u, 2u, 3u, 5u};
    Expect(first.Identity() == second.Identity(), "two results with one Metal text differ by their SPIR-V");
    second.spirv = ShaderRecompiler::SharedSpirv{};
    Expect(!second.Identity().Empty() && first.Identity() == second.Identity(), "a result without SPIR-V has another identity");
    auto other = first;
    other.msl = ShaderRecompiler::PackMslModuleWords({std::string(Source) + "\n", "fill", {Group, 1, 1}, {}});
    Expect(first.Identity() != other.Identity(), "two Metal texts share an identity");
    other = first;
    other.facts.fragmentInterlock = true;
    Expect(first.Identity() != other.Identity(), "a module fact is missing in the identity");
    other = first;
    other.scratchPoolSlotDwords = 64u;
    Expect(first.Identity() != other.Identity(), "the scratch size is missing in the identity");
    first.msl = ShaderRecompiler::SharedSpirv{};
    second = first;
    second.spirv = std::vector<std::uint32_t>{0x07230203u, 1u, 2u, 3u, 5u};
    Expect(first.Identity() != second.Identity(), "two SPIR-V modules without a Metal text share an identity");
}

void AppendOutputsTravelWithTheModule() {
    ShaderRecompiler::MslProgram program{Source, "fill", {Group, 1, 1}, {}};
    program.appends.push_back({2, 4, {{0, 0, 0}, {1, 0, 0}, {-1, 8, 4}}});
    program.appends.push_back({0, 1, {{3, 2, 2}}});
    const auto words = ShaderRecompiler::PackMslModuleWords(program);
    Expect(ShaderRecompiler::MslModuleAppends(words) == program.appends, "append outputs do not unpack as they were packed");
    const auto unpacked = ShaderRecompiler::UnpackMslModuleWords(words);
    Expect(unpacked.appends == program.appends && unpacked.source == program.source, "a module with append outputs does not unpack as it was packed");
    const std::array<ShaderRecompiler::PipelineSpecializationConstant, 1> constants{{{0u, 1u}}};
    Expect(ShaderRecompiler::MslModuleAppends(ShaderRecompiler::SpecializeMslModule(words, constants)) == program.appends, "specialization drops the append outputs");
    Expect(ShaderRecompiler::MslModuleAppends(ShaderRecompiler::PackMslModuleWords({Source, "fill", {Group, 1, 1}, {}})).empty(), "a module without append outputs reports some");
    auto reading = program;
    reading.storesMemory = false;
    const auto readingWords = ShaderRecompiler::PackMslModuleWords(reading);
    Expect(ShaderRecompiler::MslModuleStoresMemory(words) && !ShaderRecompiler::MslModuleStoresMemory(readingWords), "a module does not say whether it stores memory");
    Expect(!ShaderRecompiler::MslModuleStoresMemory(ShaderRecompiler::SpecializeMslModule(readingWords, constants)), "specialization changes whether a module stores memory");
    auto expanding = reading;
    expanding.expandsRectLists = true;
    const auto expandingWords = ShaderRecompiler::PackMslModuleWords(expanding);
    Expect(ShaderRecompiler::MslModuleExpandsRectLists(expandingWords) && !ShaderRecompiler::MslModuleExpandsRectLists(readingWords) && !ShaderRecompiler::MslModuleExpandsRectLists(words), "a module does not say whether it expands rect lists");
    Expect(!ShaderRecompiler::MslModuleStoresMemory(expandingWords) && ShaderRecompiler::UnpackMslModuleWords(expandingWords).expandsRectLists, "a module that expands rect lists does not unpack as it was packed");
    auto drawing = ShaderRecompiler::UnpackMslModuleWords(expandingWords);
    drawing.drawsRectLists = true;
    const auto drawingWords = ShaderRecompiler::PackMslModuleWords(drawing);
    Expect(ShaderRecompiler::MslModuleDrawsRectLists(drawingWords) && ShaderRecompiler::MslModuleDrawsRectLists(ShaderRecompiler::SpecializeMslModule(drawingWords, constants)) && !ShaderRecompiler::MslModuleDrawsRectLists(expandingWords), "a module does not record that it draws rect lists");
    Expect(ShaderRecompiler::MslModuleExpandsRectLists(ShaderRecompiler::SpecializeMslModule(expandingWords, constants)), "specialization changes whether a module expands rect lists");
    auto barycentric = reading;
    barycentric.readsBarycentrics = true;
    const auto barycentricWords = ShaderRecompiler::PackMslModuleWords(barycentric);
    Expect(ShaderRecompiler::MslModuleReadsBarycentrics(barycentricWords) && !ShaderRecompiler::MslModuleReadsBarycentrics(expandingWords) && !ShaderRecompiler::MslModuleExpandsRectLists(barycentricWords), "a module does not say whether it reads barycentrics");
    Expect(ShaderRecompiler::UnpackMslModuleWords(barycentricWords).readsBarycentrics && ShaderRecompiler::MslModuleReadsBarycentrics(ShaderRecompiler::SpecializeMslModule(barycentricWords, constants)), "unpacking or specialization changes whether a module reads barycentrics");
    Expect(ShaderRecompiler::MslModuleRectListRefusal(expandingWords).empty(), "a module that expands rect lists gives a reason why it does not");
    Expect(ShaderRecompiler::MslModuleRectListRefusal(readingWords) == "its vertex function cannot expand rect lists", "a module without a recorded reason does not say that it cannot expand rect lists");
    for (const auto& [refusal, reason] : std::initializer_list<std::pair<ShaderRecompiler::MslRectListRefusal, std::string_view>>{
             {ShaderRecompiler::MslRectListRefusal::NotVertex, "its program is not a vertex function"},
             {ShaderRecompiler::MslRectListRefusal::Layer, "its vertex function writes the layer"},
             {ShaderRecompiler::MslRectListRefusal::ViewportIndex, "its vertex function writes the viewport index"},
             {ShaderRecompiler::MslRectListRefusal::Resources, "its vertex function writes memory or images"}}) {
        auto refused = reading;
        refused.rectListRefusal = refusal;
        const auto refusedWords = ShaderRecompiler::PackMslModuleWords(refused);
        Expect(ShaderRecompiler::MslModuleRectListRefusal(refusedWords) == reason && ShaderRecompiler::MslModuleRectListRefusal(ShaderRecompiler::SpecializeMslModule(refusedWords, constants)) == reason, "a module does not give its reason for not expanding rect lists: " + std::string(reason));
        Expect(ShaderRecompiler::UnpackMslModuleWords(refusedWords).rectListRefusal == refusal && !ShaderRecompiler::MslModuleStoresMemory(refusedWords) && !ShaderRecompiler::MslModuleExpandsRectLists(refusedWords), "a module's reason for not expanding rect lists changes its other flags or does not unpack: " + std::string(reason));
    }
    auto pulling = expanding;
    pulling.pullsVertexAttributes = true;
    const auto pullingWords = ShaderRecompiler::PackMslModuleWords(pulling);
    Expect(ShaderRecompiler::MslModulePullsVertexAttributes(pullingWords) && !ShaderRecompiler::MslModulePullsVertexAttributes(expandingWords) && ShaderRecompiler::MslModulePullsVertexAttributes(ShaderRecompiler::SpecializeMslModule(pullingWords, constants)) && ShaderRecompiler::UnpackMslModuleWords(pullingWords).pullsVertexAttributes, "a module does not say whether it fetches its own vertex attributes, or specialization changes it");
    auto truncated = words;
    truncated.pop_back();
    Expect(Refused([&] { ShaderRecompiler::MslModuleAppends(truncated); }), "a module with a truncated append output is read");
    auto overlong = words;
    overlong[overlong.size() - 4u] = 13u;
    Expect(Refused([&] { ShaderRecompiler::MslModuleAppends(overlong); }), "an append output claiming more stores than its words is read");
}

void RequestsReachTheSource() {
    const auto words = PackMslModule(Shader());
    ShaderRequest request;
    request.words = words;
    request.entryPoint = "fill";
    request.fixedSubgroupSize = 32;
    request.sampleMask = 0x0000000fu;
    request.points = true;
    const auto translation = MslModuleTranslation(request);
    Expect(translation.entryPoint == "fill" && translation.workgroup == std::array<std::uint32_t, 3>{Group, 1, 1}, "the module's entry point or workgroup is lost");
    Expect(translation.source.ends_with(Source), "the module's source is not the end of the translation");
    Expect(translation.source.find("#define APS5_MSL_FIXED_SUBGROUP_SIZE 0x20u\n") != std::string::npos, "the subgroup size is not defined");
    Expect(translation.source.find("#define APS5_MSL_SAMPLE_MASK 0xfu\n") != std::string::npos, "the sample mask is not defined");
    Expect(translation.source.find("#define APS5_MSL_POINTS 0x1u\n") != std::string::npos, "the point flag is not defined");
    Expect(translation.source.find("#define APS5_MSL_CLIP_NEGATIVE_ONE_TO_ONE 0x0u\n") != std::string::npos, "the clip flag is not defined");
    auto renamed = request;
    renamed.entryPoint = "main";
    Expect(Refused([&] { MslModuleTranslation(renamed); }), "a pipeline naming another entry point is accepted");
    auto tessellated = request;
    tessellated.tessellation = TessellationRole::Control;
    Expect(Refused([&] { MslModuleTranslation(tessellated); }), "an MSL module without tessellation modes is accepted for a tessellation stage");
    auto modes = std::vector<std::uint32_t>(tessellated.words.begin(), tessellated.words.end());
    modes[2] = ShaderRecompiler::MslModuleTessellationFlag | 3u << 8u | 3u << 16u;
    tessellated.words = modes;
    Expect(MslModuleTranslation(tessellated).source.ends_with(Source), "an MSL module with tessellation modes is refused for a tessellation stage");
    const std::uint32_t value = 1;
    const VkSpecializationMapEntry entry{0, 0, sizeof(value)};
    const VkSpecializationInfo constants{1, &entry, sizeof(value), &value};
    auto specialized = request;
    specialized.specialization = &constants;
    Expect(MslModuleTranslation(specialized).source.find("#define APS5_SPEC_0 0x1u\n") != std::string::npos, "a specialization constant is not defined");
    const std::uint16_t narrow = 1;
    const VkSpecializationMapEntry narrowEntry{0, 0, sizeof(narrow)};
    const VkSpecializationInfo narrowConstants{1, &narrowEntry, sizeof(narrow), &narrow};
    specialized.specialization = &narrowConstants;
    Expect(Refused([&] { MslModuleTranslation(specialized); }), "a specialization constant narrower than 32 bits is accepted");
    const VkSpecializationMapEntry outside{0, 4, sizeof(value)};
    const VkSpecializationInfo outsideConstants{1, &outside, sizeof(value), &value};
    specialized.specialization = &outsideConstants;
    Expect(Refused([&] { MslModuleTranslation(specialized); }), "a specialization constant outside its data is accepted");
    auto bound = request;
    bound.bindings.push_back({0, 62, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3});
    bound.sizeSlots = {5};
    const auto boundSource = MslModuleTranslation(bound).source;
    Expect(boundSource.find("#define APS5_SLOT_0_62 3u\n") != std::string::npos && boundSource.find("#define APS5_SIZE_SLOT_0 5u\n") != std::string::npos, "a binding's slot or a set's size slot is not defined");
    auto pulled = request;
    pulled.pulledAttributes = {{3, 12, 4, 20, true, VK_FORMAT_R16G16_UINT}};
    const auto pulledSource = MslModuleTranslation(pulled).source;
    for (const auto* define : {"_FETCH aps5_fetch<ushort, uint, 2u>\n", "_BUFFER 12\n", "_OFFSET 0x4u\n", "_STRIDE 0x14u\n", "_PER_INSTANCE 0x1u\n"}) Expect(pulledSource.find(std::string("#define APS5_MSL_ATTRIBUTE_3") + define) != std::string::npos, std::string("a pulled attribute does not define ") + define);
    pulled.pulledAttributes[0].format = VK_FORMAT_D32_SFLOAT;
    Expect(Refused([&] { MslModuleTranslation(pulled); }), "a pulled attribute of a format without a fetch is accepted");
    auto main = request;
    main.entryPoint = "main";
    auto mainShader = Shader();
    mainShader.entryPoint = "main0";
    const auto mainWords = PackMslModule(mainShader);
    main.words = mainWords;
    Expect(MslModuleTranslation(main).entryPoint == "main0", "a pipeline naming main does not take the module's main0");
}

constexpr char SlotSource[] = R"(#include <metal_stdlib>
using namespace metal;

struct Set0 {
    device uint* values [[id(0)]];
};
#ifdef APS5_SLOT_0_7
#define SLOT(element) (set.values + (element))
#elif defined(APS5_MSL_GUARD_SLOTS)
[[gnu::const]] device uint* aps5_missing_slot_0_7_buffer(uint element);
#define SLOT(element) (aps5_missing_slot_0_7_buffer(uint(element)))
#else
#define SLOT(element) (static_cast<device uint*>(nullptr))
#endif

kernel void fill(constant Set0& set [[buffer(0)]], uint3 position [[thread_position_in_grid]]) {
    const uint unused = SLOT(0)[3];
    if (READS != 0u && position.x == 100u) set.values[1] = unused + SLOT(position.x)[0];
    set.values[position.x] = position.x;
}
)";

constexpr char CornerSource[] = R"(#include <metal_stdlib>
using namespace metal;

struct Corner {
    float4 position [[position]];
};

vertex Corner corner(uint corner [[vertex_id]]) {
    Corner out;
    out.position = float4(float(corner & 1u), float(corner >> 1u), 0.0, 1.0);
    return out;
}
)";

constexpr char PaintSource[] = R"(#include <metal_stdlib>
using namespace metal;

fragment float4 paint() {
    return float4(1.0);
}
)";

std::vector<std::uint32_t> GraphicsModule(const char* source, const char* entryPoint, bool storesMemory) {
    ShaderRecompiler::MslProgram program;
    program.source = source;
    program.entryPoint = entryPoint;
    program.storesMemory = storesMemory;
    return ShaderRecompiler::PackMslModuleWords(program);
}

void StoresComeFromTheModule() {
    Expect(!StageStoresMemory(GraphicsModule(PaintSource, "paint", false)), "a module that stores nothing is taken as storing");
    Expect(StageStoresMemory(GraphicsModule(PaintSource, "paint", true)), "a module that stores is taken as storing nothing");
    ShaderRecompiler::MslProgram unset;
    unset.source = PaintSource;
    unset.entryPoint = "paint";
    Expect(StageStoresMemory(ShaderRecompiler::PackMslModuleWords(unset)), "a module packed without the stores answer is taken as storing nothing");
    Expect(StageStoresMemory(PackMslModule(Shader())), "a module packed by the driver is taken as storing nothing");
    const std::vector<std::uint32_t> emptySpirv{0x07230203u, 0x00010000u, 0u, 1u, 0u};
    Expect(Refused([&] { static_cast<void>(StageStoresMemory(emptySpirv)); }), "a SPIR-V module is read as Metal text");
}

void GraphicsPipelinesKeepTheStoresAnswer() {
    const auto getInstanceProc = VulkanOnMetalInstanceProcAddr();
    const auto function = [&](const char* name) {
        const auto found = getInstanceProc(VK_NULL_HANDLE, name);
        Expect(found != nullptr, std::string("the backend lacks ") + name);
        return found;
    };
#define LOAD(name) const auto name = reinterpret_cast<PFN_##name>(function(#name))
    LOAD(vkCreateInstance);
    LOAD(vkEnumeratePhysicalDevices);
    LOAD(vkCreateDevice);
    LOAD(vkCreateRenderPass);
    LOAD(vkCreatePipelineLayout);
    LOAD(vkCreateShaderModule);
    LOAD(vkCreateGraphicsPipelines);
    LOAD(vkDestroyPipeline);
    LOAD(vkDestroyShaderModule);
#undef LOAD

    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    Expect(vkCreateInstance(&create, nullptr, &instance) == VK_SUCCESS, "vkCreateInstance failed");
    std::uint32_t count = 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    Expect(vkEnumeratePhysicalDevices(instance, &count, &physical) >= VK_SUCCESS && count == 1, "no physical device");
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    VkDevice device = VK_NULL_HANDLE;
    Expect(vkCreateDevice(physical, &deviceInfo, nullptr, &device) == VK_SUCCESS, "vkCreateDevice failed");

    VkAttachmentDescription color{};
    color.format = VK_FORMAT_R8G8B8A8_UNORM;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const VkAttachmentReference colorReference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorReference;
    VkRenderPassCreateInfo passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    passInfo.attachmentCount = 1;
    passInfo.pAttachments = &color;
    passInfo.subpassCount = 1;
    passInfo.pSubpasses = &subpass;
    VkRenderPass pass = VK_NULL_HANDLE;
    Expect(vkCreateRenderPass(device, &passInfo, nullptr, &pass) == VK_SUCCESS, "vkCreateRenderPass failed");
    const VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    Expect(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout) == VK_SUCCESS, "vkCreatePipelineLayout failed");

    const auto module = [&](const std::vector<std::uint32_t>& words) {
        VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize = words.size() * sizeof(std::uint32_t);
        moduleInfo.pCode = words.data();
        VkShaderModule made = VK_NULL_HANDLE;
        Expect(vkCreateShaderModule(device, &moduleInfo, nullptr, &made) == VK_SUCCESS, "vkCreateShaderModule failed");
        return made;
    };
    const auto hoists = [&](const std::vector<std::uint32_t>& fragmentWords) {
        const auto vertex = module(GraphicsModule(CornerSource, "corner", false));
        const auto fragment = module(fragmentWords);
        std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertex, "corner", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragment, "paint", nullptr};
        const VkPipelineColorBlendAttachmentState blend{VK_FALSE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 0xfu};
        VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blending.attachmentCount = 1;
        blending.pAttachments = &blend;
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = static_cast<std::uint32_t>(stages.size());
        pipelineInfo.pStages = stages.data();
        pipelineInfo.pColorBlendState = &blending;
        pipelineInfo.layout = layout;
        pipelineInfo.renderPass = pass;
        VkPipeline pipeline = VK_NULL_HANDLE;
        Expect(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) == VK_SUCCESS, "vkCreateGraphicsPipelines failed");
        const bool hoisted = DrawsHoistPast(pipeline);
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyShaderModule(device, vertex, nullptr);
        vkDestroyShaderModule(device, fragment, nullptr);
        return hoisted;
    };
    Expect(hoists(GraphicsModule(PaintSource, "paint", false)), "draws do not hoist past a pipeline whose MSL stages store nothing");
    Expect(!hoists(GraphicsModule(PaintSource, "paint", true)), "draws hoist past a pipeline whose MSL fragment stage stores");
    std::string refusal;
    try {
        hoists({0x07230203u, 0x00010000u, 0u, 1u, 0u});
    } catch (const std::exception& error) {
        refusal = error.what();
    }
    Expect(refusal.find("pixel stage whose module holds no Metal text") != std::string::npos, "a pipeline takes a SPIR-V fragment stage: " + refusal);
}

void AModuleRunsOnTheDevice() {
    const auto getInstanceProc = VulkanOnMetalInstanceProcAddr();
    const auto function = [&](const char* name) {
        const auto found = getInstanceProc(VK_NULL_HANDLE, name);
        Expect(found != nullptr, std::string("the backend lacks ") + name);
        return found;
    };
#define LOAD(name) const auto name = reinterpret_cast<PFN_##name>(function(#name))
    LOAD(vkCreateInstance);
    LOAD(vkEnumeratePhysicalDevices);
    LOAD(vkCreateDevice);
    LOAD(vkGetDeviceQueue);
    LOAD(vkAllocateMemory);
    LOAD(vkCreateBuffer);
    LOAD(vkGetBufferMemoryRequirements);
    LOAD(vkBindBufferMemory);
    LOAD(vkMapMemory);
    LOAD(vkCreateDescriptorSetLayout);
    LOAD(vkCreateDescriptorPool);
    LOAD(vkAllocateDescriptorSets);
    LOAD(vkUpdateDescriptorSets);
    LOAD(vkCreatePipelineLayout);
    LOAD(vkCreateShaderModule);
    LOAD(vkCreateComputePipelines);
    LOAD(vkCreateCommandPool);
    LOAD(vkAllocateCommandBuffers);
    LOAD(vkBeginCommandBuffer);
    LOAD(vkEndCommandBuffer);
    LOAD(vkCmdBindPipeline);
    LOAD(vkCmdBindDescriptorSets);
    LOAD(vkCmdDispatch);
    LOAD(vkQueueSubmit);
    LOAD(vkDeviceWaitIdle);
    LOAD(vkCreateFence);
    LOAD(vkResetFences);
    LOAD(vkGetFenceStatus);
    LOAD(vkCreateSemaphore);
    LOAD(vkWaitSemaphores);
    LOAD(vkGetSemaphoreCounterValue);
    LOAD(vkDestroyPipeline);
#undef LOAD

    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    Expect(vkCreateInstance(&create, nullptr, &instance) == VK_SUCCESS, "vkCreateInstance failed");
    std::uint32_t count = 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    Expect(vkEnumeratePhysicalDevices(instance, &count, &physical) >= VK_SUCCESS && count == 1, "no physical device");
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    VkDevice device = VK_NULL_HANDLE;
    Expect(vkCreateDevice(physical, &deviceInfo, nullptr, &device) == VK_SUCCESS, "vkCreateDevice failed");
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, 0, 0, &queue);

    const VkDeviceSize bytes = (Written + 1) * sizeof(std::uint32_t);
    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = bytes;
    bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    Expect(vkCreateBuffer(device, &bufferInfo, nullptr, &buffer) == VK_SUCCESS, "vkCreateBuffer failed");
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = 1;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    Expect(vkAllocateMemory(device, &allocation, nullptr, &memory) == VK_SUCCESS, "vkAllocateMemory failed");
    Expect(vkBindBufferMemory(device, buffer, memory, 0) == VK_SUCCESS, "vkBindBufferMemory failed");
    void* mapped = nullptr;
    Expect(vkMapMemory(device, memory, 0, bytes, 0, &mapped) == VK_SUCCESS, "vkMapMemory failed");
    auto* values = static_cast<std::uint32_t*>(mapped);
    for (std::uint32_t i = 0; i <= Written; ++i) values[i] = Sentinel;

    const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    Expect(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &setLayout) == VK_SUCCESS, "vkCreateDescriptorSetLayout failed");
    const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    Expect(vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool) == VK_SUCCESS, "vkCreateDescriptorPool failed");
    VkDescriptorSetAllocateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    setInfo.descriptorPool = descriptorPool;
    setInfo.descriptorSetCount = 1;
    setInfo.pSetLayouts = &setLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    Expect(vkAllocateDescriptorSets(device, &setInfo, &set) == VK_SUCCESS, "vkAllocateDescriptorSets failed");
    const VkDescriptorBufferInfo bufferWrite{buffer, 0, bytes};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &bufferWrite;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &setLayout;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    Expect(vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout) == VK_SUCCESS, "vkCreatePipelineLayout failed");
    const auto words = PackMslModule(Shader());
    VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize = words.size() * sizeof(std::uint32_t);
    moduleInfo.pCode = words.data();
    VkShaderModule module = VK_NULL_HANDLE;
    Expect(vkCreateShaderModule(device, &moduleInfo, nullptr, &module) == VK_SUCCESS, "vkCreateShaderModule failed");
    VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineInfo.stage.module = module;
    pipelineInfo.stage.pName = "fill";
    pipelineInfo.layout = pipelineLayout;
    VkPipeline pipeline = VK_NULL_HANDLE;
    Expect(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) == VK_SUCCESS, "vkCreateComputePipelines failed");

    VkCommandPoolCreateInfo commandPoolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool commandPool = VK_NULL_HANDLE;
    Expect(vkCreateCommandPool(device, &commandPoolInfo, nullptr, &commandPool) == VK_SUCCESS, "vkCreateCommandPool failed");
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    Expect(vkAllocateCommandBuffers(device, &commandInfo, &commands) == VK_SUCCESS, "vkAllocateCommandBuffers failed");
    const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    Expect(vkBeginCommandBuffer(commands, &begin) == VK_SUCCESS, "vkBeginCommandBuffer failed");
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &set, 0, nullptr);
    vkCmdDispatch(commands, Groups, 1, 1);
    Expect(vkEndCommandBuffer(commands) == VK_SUCCESS, "vkEndCommandBuffer failed");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    Expect(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS, "vkQueueSubmit failed");
    Expect(vkDeviceWaitIdle(device) == VK_SUCCESS, "vkDeviceWaitIdle failed");

    for (std::uint32_t i = 0; i < Written; ++i) Expect(values[i] == i * 3u + 32u, "value " + std::to_string(i) + " is " + std::to_string(values[i]) + ", not " + std::to_string(i * 3u + 32u));
    Expect(values[Written] == Sentinel, "the value after the last thread was written");

    VkSemaphoreTypeCreateInfo timelineInfo{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    timelineInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &timelineInfo, 0};
    VkSemaphore timeline = VK_NULL_HANDLE;
    Expect(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &timeline) == VK_SUCCESS, "vkCreateSemaphore failed");
    const VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    Expect(vkCreateFence(device, &fenceInfo, nullptr, &fence) == VK_SUCCESS, "vkCreateFence failed");
    constexpr std::uint64_t Rounds = 400;
    std::uint32_t early = 0;
    for (std::uint64_t round = 1; round <= Rounds; ++round) {
        VkPipeline passing = VK_NULL_HANDLE;
        Expect(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &passing) == VK_SUCCESS, "vkCreateComputePipelines failed for a short-lived pipeline");
        Expect(vkAllocateCommandBuffers(device, &commandInfo, &commands) == VK_SUCCESS && vkBeginCommandBuffer(commands, &begin) == VK_SUCCESS, "a command buffer of the timeline rounds is refused");
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, passing);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdDispatch(commands, Groups, 1, 1);
        Expect(vkEndCommandBuffer(commands) == VK_SUCCESS && vkResetFences(device, 1, &fence) == VK_SUCCESS, "a round of the timeline is refused");
        VkTimelineSemaphoreSubmitInfo values64{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        values64.signalSemaphoreValueCount = 1;
        values64.pSignalSemaphoreValues = &round;
        submit.pNext = &values64;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &timeline;
        Expect(vkQueueSubmit(queue, 1, &submit, fence) == VK_SUCCESS, "vkQueueSubmit failed with a timeline");
        if (round % 2 == 0) {
            std::uint64_t reached = 0;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (reached < round) {
                Expect(vkGetSemaphoreCounterValue(device, timeline, &reached) == VK_SUCCESS, "vkGetSemaphoreCounterValue failed");
                Expect(std::chrono::steady_clock::now() < deadline, "a timeline value is not reached within 10 s");
            }
        } else {
            VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
            wait.semaphoreCount = 1;
            wait.pSemaphores = &timeline;
            wait.pValues = &round;
            Expect(vkWaitSemaphores(device, &wait, 10'000'000'000ull) == VK_SUCCESS, "vkWaitSemaphores failed");
        }
        early += vkGetFenceStatus(device, fence) == VK_SUCCESS ? 0u : 1u;
        vkDestroyPipeline(device, passing, nullptr);
    }
    Expect(vkDeviceWaitIdle(device) == VK_SUCCESS, "vkDeviceWaitIdle failed after the timeline");
    Expect(early == 0, "a timeline value was reported before Metal completed its command buffer in " + std::to_string(early) + " of " + std::to_string(Rounds) + " rounds");

    const auto builds = [&](bool reads) {
        auto shader = Shader();
        shader.source = "#define READS " + std::string(reads ? "1u\n" : "0u\n") + SlotSource;
        const auto slotWords = PackMslModule(shader);
        moduleInfo.codeSize = slotWords.size() * sizeof(std::uint32_t);
        moduleInfo.pCode = slotWords.data();
        Expect(vkCreateShaderModule(device, &moduleInfo, nullptr, &pipelineInfo.stage.module) == VK_SUCCESS, "vkCreateShaderModule failed for a module with a missing slot");
        VkPipeline built = VK_NULL_HANDLE;
        return vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &built) == VK_SUCCESS && built != VK_NULL_HANDLE;
    };
    Expect(builds(false) && AgcDriver::Graphics::EmptySlotSummary().starts_with("missing 0 slots"), "a missing slot whose value nothing uses is reported");
    if (!AgcDriver::Graphics::LogsEmptySlots()) {
        std::string refusal;
        try {
            builds(true);
        } catch (const std::exception& error) {
            refusal = error.what();
        }
        Expect(refusal.ends_with("reads slots its binding list lacks: 7"), "a missing slot the text reads does not stop the pipeline by name: " + refusal);
        return;
    }
    Expect(builds(true) && AgcDriver::Graphics::EmptySlotSummary().starts_with("missing 1 slots in 1 uses"), "a missing slot the text reads is not reported, or its pipeline is not built");
}

}

void CompilerMessagesNameTheirSlots() {
    using AgcDriver::Graphics::MissingSlotBindings;
    Expect(MissingSlotBindings("'_Z21aps5_missing_slot_0_7j' and '_Z28aps5_missing_slot_0_29_bufferj' and '_Z21aps5_missing_slot_0_7j'") == std::vector<std::uint32_t>{7u, 29u}, "the missing slots of a compiler message are not read");
    Expect(MissingSlotBindings("program_source:3: error").empty(), "a compiler message without a missing slot names one");
}

int main(int argc, char** argv) {
    const bool stops = argc == 2 && std::string_view(argv[1]) == "--missing-slot-stops";
    if (stops) unsetenv("APS5_LOG_EMPTY_SLOTS");
    else setenv("APS5_LOG_EMPTY_SLOTS", "1", 1);
    try {
        if (stops) {
            AModuleRunsOnTheDevice();
            std::puts("metal msl module: a missing slot stops its pipeline");
            return 0;
        }
        CompilerMessagesNameTheirSlots();
        ModulesPackAndUnpack();
        SpecializationWritesOnlyNamedConstants();
        SpecializationChecksItsValues();
        IdentityComesFromTheText();
        AppendOutputsTravelWithTheModule();
        RequestsReachTheSource();
        StoresComeFromTheModule();
        AModuleRunsOnTheDevice();
        GraphicsPipelinesKeepTheStoresAnswer();
        std::puts("metal msl module: passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
