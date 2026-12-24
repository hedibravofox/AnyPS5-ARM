#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"
#include "DepthFastClearHarness.hpp"
#include "Recompiler.hpp"
#include "ReferenceRuns.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <vector>

namespace {

using AgcDriver::Graphics::Require;
using ReferenceRuns::Directory;
using ReferenceRuns::Expect;
using ReferenceRuns::Run;
using AgcDriver::VulkanDevice;
using namespace AgcDriver::Metal;

constexpr std::uint32_t Threads = 32u;
constexpr std::uint32_t Groups = 64u;
constexpr std::size_t SurfaceBytes = 65536u;
alignas(256) std::array<std::uint32_t, Threads> Stored{};
alignas(256) std::array<std::uint32_t, Threads * Groups + 1u> Claimed{};
std::array<std::uint32_t, Threads * Groups + 1u> LeftByClaim{};
std::array<std::byte, SurfaceBytes * 2u> Pixels{};
constexpr std::uint32_t Samples = 4u;
std::array<std::byte, SurfaceBytes * 2u> SampledPixels{};
std::array<std::byte, SurfaceBytes * 2u> SampledDepth{};

alignas(256) constexpr std::array<std::uint32_t, 6> StoreCode{
    0x34020082u, 0x7e0402ffu, 0x12345678u, 0xe0701000u, 0x80000201u, 0xbf810000u
};

alignas(256) constexpr std::array<std::uint32_t, 6> WrongStoreCode{
    0x34020082u, 0x7e0402ffu, 0x12345679u, 0xe0701000u, 0x80000201u, 0xbf810000u
};

alignas(256) constexpr std::array<std::uint32_t, 9> ClaimCode{
    0x7e020281u, 0xe0c84000u, 0x80000100u, 0xbf8c0000u, 0x34040282u, 0x7e000204u, 0xe0701004u, 0x80000002u, 0xbf810000u
};

std::span<const std::byte> Bytes(std::span<const std::uint32_t> words) {
    return std::as_bytes(words);
}

ReferenceOrder Classify(std::span<const std::uint32_t> spirv, std::span<const std::uint32_t> again, std::span<const std::uint32_t> metal, std::vector<ReferenceRecords> records) {
    ReferenceRun run;
    run.spirv = Bytes(spirv);
    run.again = {Bytes(again)};
    run.metal = Bytes(metal);
    run.targets.push_back({0u, spirv.size_bytes(), std::move(records)});
    return ClassifyReference(run);
}

void CheckHashes() {
    const std::array<std::uint32_t, 6> first{7u, 1u, 2u, 3u, 4u, 9u};
    const std::array<std::uint32_t, 6> swapped{7u, 3u, 4u, 1u, 2u, 9u};
    const std::array<std::uint32_t, 6> mixed{7u, 1u, 4u, 3u, 2u, 9u};
    const std::array<std::uint32_t, 6> header{8u, 1u, 2u, 3u, 4u, 9u};
    const std::vector<ReferenceRecords> pairs{{4u, 20u, 8u}};
    const auto expected = ReferenceHash(Bytes(first), pairs);
    Require(ReferenceHash(Bytes(first)) != ReferenceHash(Bytes(swapped)), "a hash in order does not see two swapped records");
    Require(expected == ReferenceHash(Bytes(swapped), pairs), "a hash of records in any order sees their order");
    Require(expected != ReferenceHash(Bytes(mixed), pairs), "a hash of records in any order misses words that changed their record");
    Require(expected != ReferenceHash(Bytes(header), pairs), "a hash of records in any order misses the word before them");
    Require(ReferenceHash(Bytes(first).first(23)) != ReferenceHash(Bytes(first)), "a hash misses the last byte");
    std::array<std::uint32_t, 67> longer{};
    for (std::uint32_t index = 0; index < longer.size(); ++index) longer[index] = index * 3u;
    const auto whole = ReferenceHash(Bytes(longer));
    for (std::size_t bit = 0; bit < longer.size() * 32u; ++bit) {
        longer[bit / 32u] ^= 1u << (bit % 32u);
        Require(ReferenceHash(Bytes(longer)) != whole, "a hash misses bit " + std::to_string(bit) + " of a long buffer");
        longer[bit / 32u] ^= 1u << (bit % 32u);
    }
    std::swap_ranges(longer.begin(), longer.begin() + 16, longer.begin() + 16);
    Require(ReferenceHash(Bytes(longer)) != whole, "a hash does not see two swapped parts of a long buffer");
    bool refused = false;
    try {
        static_cast<void>(ReferenceHash(Bytes(first), std::vector<ReferenceRecords>{{4u, 21u, 8u}}));
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused, "a range that holds no whole records was accepted");

    Require(Classify(first, first, first, pairs) == ReferenceOrder::Fixed, "equal results are not fixed");
    Require(Classify(first, first, mixed, pairs) == ReferenceOrder::Fixed, "a wrong Metal result was taken for one that depends on thread order");
    Require(Classify(first, swapped, first, pairs) == ReferenceOrder::Reordered, "records in another order in the second SPIR-V run are not reported");
    Require(Classify(first, first, swapped, pairs) == ReferenceOrder::Reordered, "records in another order in the Metal run are not reported");
    Require(Classify(first, swapped, first, {}) == ReferenceOrder::Varying, "two different SPIR-V results are not reported");
    Require(Classify(first, mixed, first, pairs) == ReferenceOrder::Varying, "two different sets of records are not reported");
}

std::vector<std::string> Lines(const std::string& path) {
    std::ifstream file(path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(file, line);) lines.push_back(line);
    return lines;
}

void CheckChanges() {
    std::array<std::uint32_t, 65> before{};
    auto after = before;
    Require(ReferenceChange(Bytes(before), Bytes(after)).empty(), "a run that changed nothing keeps bytes");
    after[3] = 1u;
    after[33] = 2u;
    after[64] = 3u;
    const auto change = ReferenceChange(Bytes(before), Bytes(after));
    Require(change.size() == 3u * 16u + 64u + 64u + 4u, "a kept result has " + std::to_string(change.size()) + " bytes");
    auto restored = before;
    ApplyReferenceChange(change, std::as_writable_bytes(std::span(restored)));
    Require(restored == after, "a kept result does not restore what the run left");
    for (const std::size_t part : {std::size_t{8}, change.size() - 1u}) {
        bool refused = false;
        try {
            ApplyReferenceChange(std::span(change).first(part), std::as_writable_bytes(std::span(restored)));
        } catch (const std::exception&) {
            refused = true;
        }
        Require(refused, "a kept result that is cut off was accepted");
    }
}

void CheckLimit(const std::string& directory) {
    const std::array<std::uint32_t, 2> first{1u, 2u};
    const std::array<std::uint32_t, 2> second{2u, 1u};
    const auto path = directory + "/limit";
    ReferenceRecorder recorder(path, "test", 30u);
    ReferenceRun run;
    run.before = run.spirv = Bytes(first);
    run.metal = Bytes(second);
    run.again = {run.metal};
    run.targets.push_back({0u, 8u, {}});
    recorder.Record(run);
    bool refused = false;
    try {
        recorder.Record(run);
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused && std::filesystem::file_size(path + ".kept") == 24u, "kept results went over their limit");
    refused = false;
    try {
        ReferenceRecorder again(path, "test");
    } catch (const std::exception&) {
        refused = true;
    }
    Require(refused, "an existing record was overwritten");
}

void CheckValues(const std::string& directory) {
    const std::array<std::uint32_t, 40> before{};
    std::array<std::uint32_t, 40> common{};
    for (std::uint32_t index = 0; index < common.size(); ++index) common[index] = 100u + index;
    auto rare = common;
    rare[5] = 1u;
    auto other = common;
    other[20] = 2u;
    auto both = rare;
    both[20] = 2u;
    auto unseen = common;
    unseen[5] = 3u;
    auto elsewhere = rare;
    elsewhere[30] = 1u;
    const auto record = [&](const std::string& name, const std::string& list, std::uint32_t repeats, std::span<const std::uint32_t> metal) {
        const auto path = directory + "/" + name;
        if (!list.empty()) std::ofstream(path + ".list") << list;
        const std::array<std::uint64_t, 2> modules{7u, 0xabcdef0123456789u};
        const std::array<std::uint64_t, 1> others{7u};
        ReferenceRecorder recorder(path, "test", ReferenceRecorder::KeptLimit, list.empty() ? "" : path + ".list");
        Require(recorder.Repeats(ReferenceKind::Draw, 0u, modules, 160u) == repeats, "draw 0 runs a wrong number of times");
        Require(recorder.Repeats(ReferenceKind::Dispatch, 0u, others, 160u) == 1u, "a dispatch that is not in the list is repeated");
        Require(recorder.Repeats(ReferenceKind::Draw, 0u, modules, ReferenceRecorder::RepeatedBytesLimit) == 1u, "a draw is repeated beyond the memory limit");
        ReferenceRun run;
        run.kind = ReferenceKind::Draw;
        run.number = recorder.Next(ReferenceKind::Draw);
        run.modules = {7u};
        run.before = Bytes(before);
        run.spirv = Bytes(common);
        run.again.assign(repeats, Bytes(common));
        run.again[0] = Bytes(rare);
        if (repeats > 1u) run.again[30] = Bytes(other);
        run.metal = Bytes(metal);
        run.targets.push_back({0u, sizeof(common), {}});
        recorder.Record(run);
        return std::pair{path, recorder.Summary()};
    };
    const auto check = [&](const std::string& path, std::span<const std::uint32_t> start, std::span<const std::uint32_t> metal) {
        ReferenceChecker checker(path, "test");
        const auto line = checker.Next(ReferenceKind::Draw);
        Require(line != nullptr, "the record has no draw 0");
        ReferenceRun run;
        run.kind = ReferenceKind::Draw;
        run.modules = {8u};
        run.before = Bytes(start);
        run.metal = Bytes(metal);
        run.targets.push_back({0u, metal.size_bytes(), {}});
        const auto restore = checker.Restore(*line, run.targets);
        checker.Check(*line, run);
        return std::pair{checker.Summary(), restore};
    };
    const auto expect = [](const std::string& text, const std::string& part) { Require((text.find(part) != std::string::npos), "expected \"" + part + "\" in " + text); };
    const auto [listed, summary] = record("listed", "draw 0 any other text\n", ReferenceRecorder::ListedRepeats, rare);
    expect(summary, "1 of them with every value listed");
    expect(summary, "Metal differs from SPIR-V in 0");
    expect(check(listed, before, common).first, "1 equal");
    for (const auto& result : {rare, other, both}) {
        const auto text = check(listed, before, result).first;
        expect(text, "1 with values several SPIR-V runs gave");
        expect(text, "result: clean");
    }
    expect(check(listed, before, unseen).first, "result: fault, first at draw 0");
    expect(check(listed, before, elsewhere).first, "result: fault, first at draw 0");
    expect(check(listed, common, elsewhere).first, "1 from other memory");
    expect(check(listed, before, std::span(common).first(39)).first, "result: fault, first at draw 0");
    const auto restore = check(listed, before, common).second;
    auto restored = before;
    for (const auto& copy : restore.copies) std::memcpy(reinterpret_cast<std::byte*>(restored.data()) + copy.destination, restore.bytes.data() + copy.source, copy.bytes);
    Require(restored == rare, "the kept result is not the one the recorded Metal run left");
    expect(record("named", "modules 0000000000000007,abcdef0123456789\n", ReferenceRecorder::ListedRepeats, rare).second, "1 of them with every value listed");
    expect(record("another", "draw 1\nmodules abcdef0123456789,0000000000000007\n", 1u, rare).second, "0 of them with every value listed");
    expect(record("outside", "draw 0\n", ReferenceRecorder::ListedRepeats, unseen).second, "Metal differs from SPIR-V in 1");
    const auto [unlisted, second] = record("unlisted", "", 1u, common);
    expect(second, "0 of them with every value listed");
    expect(check(unlisted, before, common).first, "1 equal");
    const auto unsettled = check(unlisted, before, elsewhere).first;
    expect(unsettled, "1 without a list of their values");
    expect(unsettled, "result: incomplete");

    std::vector<std::array<std::uint32_t, 2>> spread(5);
    std::vector<std::span<const std::byte>> runs;
    for (std::uint32_t index = 0; index < spread.size(); ++index) {
        spread[index] = {index, 9u};
        runs.push_back(Bytes(spread[index]));
    }
    Require(SettleReference(runs[0], std::span(runs).first(4)).has_value(), "four values of a word are not listed");
    Require(!SettleReference(runs[0], runs).has_value(), "a word with a fifth value counts as settled");
    std::vector<std::uint32_t> wide(4097u, 1u);
    const std::vector<std::uint32_t> zeros(4097u, 0u);
    const std::array<std::span<const std::byte>, 1> changed{Bytes(wide)};
    Require(!SettleReference(Bytes(zeros), changed).has_value(), "a result that varies in 4097 words counts as settled");
    for (const auto& [file, gpu] : {std::pair{listed, "another"}, std::pair{listed + ".list", "test"}}) {
        bool refused = false;
        try {
            ReferenceChecker checker(file, gpu);
        } catch (const std::exception&) {
            refused = true;
        }
        Require(refused, "a record of another set-up or another file was accepted");
    }
}

void Dispatch(VulkanDevice& device, std::span<const std::uint32_t> code, std::span<std::uint32_t> output, std::uint32_t groups) {
    const auto address = reinterpret_cast<std::uintptr_t>(output.data());
    const std::array<std::uint32_t, 4> userData{static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), static_cast<std::uint32_t>(output.size_bytes()), 0x31016facu};
    const auto program = reinterpret_cast<std::uintptr_t>(code.data());
    const std::array<ShaderRecompiler::MemoryRegion, 1> memory{{{program, std::as_bytes(code)}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{Threads, 1u, 1u}, 0u, {true, false, false}, false, 1u};
    ShaderRecompiler::RecompileRequest request{
        {ShaderRecompiler::ShaderStage::Compute, program, code, 0u, {}},
        {32u, 0u, userData, compute, std::nullopt, std::nullopt, memory},
        device.Target(),
        {0u, 0u, 0u, 128u}
    };
    request.useCache = false;
    const auto result = ShaderRecompiler::Recompile(request);
    Require(!result.msl.empty(), "the program has no Metal text: " + result.mslRefusal);
    device.Dispatch(result, groups, 1u, 1u, {}, program);
    device.WaitIdle();
}

std::uintptr_t AlignedSurface(std::span<std::byte> storage) {
    void* pointer = storage.data();
    std::size_t space = storage.size();
    const auto surface = reinterpret_cast<std::uintptr_t>(std::align(SurfaceBytes, SurfaceBytes, pointer, space));
    Require(surface != 0u, "the draw's surface cannot be aligned");
    return surface;
}

void Draw(VulkanDevice& device, const DepthFastClearHarness::Shaders& compiled) {
    using namespace DepthFastClearHarness;
    const auto surface = AlignedSurface(::Pixels);
    const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
        {ShaderStage::Vertex, &compiled.vertex, 0},
        {ShaderStage::Fragment, &compiled.pixel, PixelPushOffset(compiled.vertexPush, device.Target())}
    }};
    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, 32u, 32u, std::nullopt, std::nullopt};
    state.color = {surface, {Width, Height}, VK_FORMAT_R8G8B8A8_UNORM, SurfaceBytes, 0xe4u};
    state.color.surfaceAddress = state.color.address;
    state.color.surfaceExtent = state.color.extent;
    state.color.tileMode = AgcDriver::Graphics::ColorTileMode::RenderTarget;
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
    device.Draw(state, {0, static_cast<std::uint32_t>(Triangles().size()), 0, 1, 0, false}, shaders);
    device.WaitIdle();
}

void DrawSamples(VulkanDevice& device, const DepthFastClearHarness::Shaders& compiled, std::uint16_t samples) {
    using namespace DepthFastClearHarness;
    const std::array<AgcDriver::Graphics::CompiledShader, 2> shaders{{
        {ShaderStage::Vertex, &compiled.vertex, 0},
        {ShaderStage::Fragment, &compiled.pixel, PixelPushOffset(compiled.vertexPush, device.Target())}
    }};
    AgcDriver::Graphics::State state{};
    state.stages = {AgcDriver::Graphics::ShaderPath::Vertex, 0u, 32u, 32u, std::nullopt, std::nullopt};
    state.color = {AlignedSurface(SampledPixels), {Width, Height}, VK_FORMAT_R16G16B16A16_SFLOAT, SurfaceBytes, 0xe4u};
    state.color.tileMode = AgcDriver::Graphics::ColorTileMode::RenderTarget;
    state.color.elementBytes = 8u;
    state.color.surfaceAddress = state.color.address;
    state.color.surfaceExtent = state.color.extent;
    state.color.samples = Samples;
    state.colors = {state.color};
    state.hasColorTarget = true;
    state.depth = AgcDriver::Graphics::DepthTarget{AlignedSurface(SampledDepth), 0, {Width, Height}, VK_FORMAT_D32_SFLOAT, 1.0f, 0, 0, false, Samples};
    state.depthTest = true;
    state.depthWrite = true;
    state.depthCompare = VK_COMPARE_OP_LESS_OR_EQUAL;
    state.samples = Samples;
    state.quadSampleMask.fill(samples);
    state.renderExtent = {Width, Height};
    state.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    state.viewport = {0, static_cast<float>(Height), static_cast<float>(Width), -static_cast<float>(Height), 0, 1};
    state.negativeOneToOne = false;
    state.scissor = {{0, 0}, {Width, Height}};
    state.cullMode = VK_CULL_MODE_NONE;
    state.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    state.blend.blendEnable = VK_TRUE;
    state.blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.colorBlendOp = VK_BLEND_OP_ADD;
    state.blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    state.blend.alphaBlendOp = VK_BLEND_OP_ADD;
    state.blend.colorWriteMask = 15;
    state.blends = {state.blend};
    device.Draw(state, {0, static_cast<std::uint32_t>(Triangles().size()), 0, 1, 0, false}, shaders);
    device.WaitIdle();
}

struct Entry {
    std::string order;
    std::string before;
    std::string kept;
    std::vector<std::array<std::string, 3>> results;
};

Entry Find(const std::vector<std::string>& lines, const std::string& name) {
    for (const auto& line : lines) {
        if (!line.starts_with(name + ' ')) continue;
        std::vector<std::string> words;
        for (std::size_t at = 0; at < line.size();) {
            const auto end = std::min(line.find(' ', at), line.size());
            words.push_back(line.substr(at, end - at));
            at = end + 1u;
        }
        Require(words.size() > 12u && words[3] == "program" && words[5] == "modules" && words[7] == "before" && words[9] == "kept" && words[11] == "results", "unexpected line: " + line);
        Entry entry{words[2], words[8], words[10], {}};
        for (std::size_t index = 12u; index < words.size(); ++index) {
            const auto first = words[index].find(':');
            const auto second = words[index].find(':', first + 1u);
            entry.results.push_back({words[index].substr(0, first), words[index].substr(first + 1u, second - first - 1u), words[index].substr(second + 1u)});
        }
        return entry;
    }
    throw std::runtime_error("the record has no line for " + name);
}

void CheckRecord(const std::string& path) {
    const auto lines = Lines(path);
    Require(lines.size() == 10u, "the record has " + std::to_string(lines.size()) + " lines, expected 5 of its header, 4 dispatches and 1 draw");
    Require(lines[0] == "anyps5-reference 2" && lines[1].size() > 6u && lines[2].size() > 4u && lines[3].size() == 40u && lines[4].starts_with("driver ") && lines[4].size() == 39u, "the record's header is incomplete");
    const auto first = Find(lines, "dispatch 0");
    const auto second = Find(lines, "dispatch 1");
    for (const auto* entry : {&first, &second}) Require(entry->order == "fixed" && entry->kept == "-", "a plain store does not have a fixed result");
    Require(first.results == second.results && first.before != second.before, "the second store does not start from the first one's result");
    for (const auto& result : first.results) Require(result[1] == result[2], "the Metal result of a plain store differs");

    const auto claim = Find(lines, "dispatch 2");
    if (claim.order == "fixed") {
        Require(claim.kept == "-" && std::filesystem::file_size(path + ".kept") == 0u, "a fixed result was kept");
    } else {
        std::ifstream file(path + ".kept", std::ios::binary);
        const std::string kept((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const std::string left(reinterpret_cast<const char*>(LeftByClaim.data()), sizeof(LeftByClaim));
        std::istringstream range(claim.kept);
        std::string size;
        std::getline(range, size, '+');
        Require(size == "0", "the first kept result does not start the file");
        std::size_t at = 0;
        bool found = false;
        for (const auto& result : claim.results) {
            Require(static_cast<bool>(std::getline(range, size, '+')), "a target has no kept range in " + claim.kept);
            const auto bytes = std::stoull(size);
            Require(bytes <= kept.size() - at, "the kept range " + claim.kept + " is larger than the file");
            std::string restored(std::stoull(result[0]), '\0');
            ApplyReferenceChange(std::as_bytes(std::span(kept).subspan(at, bytes)), std::as_writable_bytes(std::span(restored)));
            found = found || restored.find(left) != std::string::npos;
            at += bytes;
        }
        Require(at == kept.size(), "the kept range " + claim.kept + " is not the whole file");
        Require(found, "the kept bytes are not the ones the dispatch left in memory");
    }
    std::printf("claims in thread order: %s\n", claim.order.c_str());

    const auto draw = Find(lines, "draw 0");
    Require(draw.order == "fixed" && draw.results.size() == 1u && draw.results[0][1] == draw.results[0][2], "the draw's record is wrong");
}

void CheckSampleRecord(const std::string& path) {
    using namespace DepthFastClearHarness;
    const auto lines = Lines(path);
    const auto first = Find(lines, "draw 0");
    const auto second = Find(lines, "draw 1");
    for (const auto* entry : {&first, &second}) {
        Require(entry->order == "fixed" && entry->kept == "-", "a draw with four samples does not start each run from the same samples");
        Require(entry->results.size() == 2u, "a draw with four samples has " + std::to_string(entry->results.size()) + " targets in the record");
        Require(entry->results[0][0] == std::to_string(Width * Height * Samples * 8u) && entry->results[1][0] == std::to_string(Width * Height * Samples * 4u), "a target's samples are not all in the record: " + entry->results[0][0] + " and " + entry->results[1][0] + " bytes");
        for (const auto& result : entry->results) Require(result[1] == result[2], "the Metal samples differ from the SPIR-V ones");
    }
    Require(first.before != second.before && first.results[0][1] != second.results[0][1], "the second draw did not add to the first one's samples");
    Require(first.results[1][1] == second.results[1][1], "the second draw changed the depth samples");
}

int SampleChild(const std::string& mode, const std::string& path) {
    const bool record = mode == "samples-record";
    if (record) setenv("APS5_VERIFY_MSL", "1", 1);
    else unsetenv("APS5_VERIFY_MSL");
    setenv("APS5_SYNC_DISPATCH", "1", 1);
    setenv(record ? "APS5_RECORD_REFERENCE" : "APS5_CHECK_REFERENCE", path.c_str(), 1);
    const auto device = OpenVulkanTestDevice();
    if (!device) return VulkanTestSkipped;
    const auto shaders = DepthFastClearHarness::Compile(*device);
    DrawSamples(*device, shaders, 0xffffu);
    DrawSamples(*device, shaders, mode == "samples-last" ? 0x7777u : 0xffffu);
    if (record) CheckSampleRecord(path);
    return 0;
}

std::string ModulesOf(const std::string& path, const std::string& start) {
    std::ifstream lines(path);
    for (std::string line; std::getline(lines, line);) {
        if (!line.starts_with(start)) continue;
        std::istringstream words(line.substr(line.find(" modules ")));
        std::string word;
        std::string modules;
        words >> word >> modules;
        return modules;
    }
    throw std::runtime_error("the record has no line " + start);
}

int Child(const std::string& mode, const std::string& path) {
    if (mode.starts_with("samples-")) return SampleChild(mode, path);
    const bool record = mode == "record" || mode == "repeat";
    if (record) setenv("APS5_VERIFY_MSL", "1", 1);
    else unsetenv("APS5_VERIFY_MSL");
    setenv("APS5_SYNC_DISPATCH", "1", 1);
    setenv(record ? "APS5_RECORD_REFERENCE" : "APS5_CHECK_REFERENCE", path.c_str(), 1);
    if (mode == "repeat") setenv("APS5_REFERENCE_REPEAT", (path + ".list").c_str(), 1);
    const auto device = OpenVulkanTestDevice();
    if (!device) return VulkanTestSkipped;
    Dispatch(*device, StoreCode, Stored, 1u);
    Require(std::ranges::all_of(Stored, [](std::uint32_t word) { return word == StoreCode[2]; }), "the store did not run");
    if (mode == "short") return 0;
    Dispatch(*device, mode == "wrong" ? WrongStoreCode : StoreCode, Stored, 1u);
    Dispatch(*device, ClaimCode, Claimed, Groups);
    Require(Claimed[0] == Threads * Groups, "the claims did not run once: " + std::to_string(Claimed[0]));
    for (std::uint32_t group = 0; group < Groups; ++group) Require(std::count(Claimed.begin() + 1, Claimed.end(), group) == Threads, "group " + std::to_string(group) + " did not claim one slot per thread");
    LeftByClaim = Claimed;
    Dispatch(*device, mode == "later" ? WrongStoreCode : StoreCode, Claimed, 1u);
    Draw(*device, DepthFastClearHarness::Compile(*device));
    if (mode == "record") CheckRecord(path);
    return 0;
}

}

int main(int argc, char** argv) {
    try {
        if (argc == 3) return Child(argv[1], argv[2]);
        CheckHashes();
        const Directory directory;
        CheckChanges();
        CheckLimit(directory.path);
        CheckValues(directory.path);
        const auto path = directory.path + "/record";
        if (Run(argv[0], "record", path).code == VulkanTestSkipped) return VulkanTestSkipped;
        const auto unchanged = Run(argv[0], "check", path);
        Expect(unchanged, " 0 different, 0 after a difference, 0 from other memory, ");
        Expect(unchanged, " 0 no longer compared, 0 not in the record, 0 of the record not reached, ");
        Expect(unchanged, (unchanged.text.find("check: 5 equal") != std::string::npos) ? "result: clean" : "check: 4 equal");
        Expect(Run(argv[0], "wrong", path), "result: fault, first at dispatch 1");
        const auto later = Run(argv[0], "later", path);
        Expect(later, " 1 different, 0 after a difference, 0 from other memory, ");
        Expect(later, "result: fault, first at dispatch 3");
        const auto shorter = Run(argv[0], "short", path);
        Expect(shorter, "check: 1 equal");
        Expect(shorter, " 4 of the record not reached, ");
        Expect(shorter, "result: incomplete");
        const auto repeated = directory.path + "/repeated";
        std::ofstream(repeated + ".list") << "dispatch 0\ndispatch 2\ndraw 0\n";
        Expect(Run(argv[0], "repeat", repeated), ", 3 run 32 times");
        Expect(Run(argv[0], "check", repeated), " 0 different, 0 after a difference, 0 from other memory, ");
        const auto named = directory.path + "/by-modules";
        std::ofstream(named + ".list") << "modules " << ModulesOf(path, "dispatch 0 ") << '\n';
        Expect(Run(argv[0], "repeat", named), ", 3 run 32 times");
        const auto samples = directory.path + "/samples";
        static_cast<void>(Run(argv[0], "samples-record", samples));
        const auto same = Run(argv[0], "samples-check", samples);
        Expect(same, "check: 2 equal");
        Expect(same, "result: clean");
        Expect(Run(argv[0], "samples-last", samples), "result: fault, first at draw 1");
        std::puts("a reference record holds every checked dispatch and draw, and a run with Metal text alone is checked against it");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
