#include "prx/libSceAgcDriver/Execution/include/MetalShaderCache.hpp"

#include <unistd.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace AgcDriver::Metal;

constexpr std::array<std::uint32_t, 31> ComputeModule{
    0x07230203u, 0x00010300u, 0u, 5u, 0u,
    0x00020011u, 1u,
    0x0003000eu, 0u, 1u,
    0x0005000fu, 5u, 3u, 0x6e69616du, 0u,
    0x00060010u, 3u, 17u, 4u, 2u, 1u,
    0x00020013u, 1u,
    0x00030021u, 2u, 1u,
    0x00050036u, 1u, 3u, 0u, 2u,
};

constexpr std::array<std::uint32_t, 4> ComputeBody{0x000200f8u, 4u, 0x000100fdu, 0x00010038u};

void Expect(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("metal shader cache: " + what);
}

std::vector<std::uint32_t> Module() {
    std::vector<std::uint32_t> words(ComputeModule.begin(), ComputeModule.end());
    words.insert(words.end(), ComputeBody.begin(), ComputeBody.end());
    return words;
}

ShaderRequest Request(const std::vector<std::uint32_t>& words) {
    ShaderRequest request;
    request.spirv = words;
    request.entryPoint = "main";
    request.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    request.bindings.push_back({0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 0, false});
    request.setCount = 1;
    request.sizeSlots = {1};
    request.languageMinor = 1;
    return request;
}

bool Same(const ShaderTranslation& left, const ShaderTranslation& right) {
    return left.source == right.source && left.entryPoint == right.entryPoint && left.workgroup == right.workgroup;
}

std::vector<char> FileBytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void WriteBytes(const std::filesystem::path& path, const std::vector<char>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void KeysFollowTheRequest(const std::vector<std::uint32_t>& words) {
    const auto request = Request(words);
    const auto key = TranslationKeyOf(request);
    Expect(key == TranslationKeyOf(Request(words)), "two equal requests have different keys");
    auto other = words;
    other[19] = 3u;
    Expect(key != TranslationKeyOf(Request(other)), "a changed code word keeps the key");
    auto changed = request;
    changed.entryPoint = "other";
    Expect(key != TranslationKeyOf(changed), "a changed entry point keeps the key");
    changed = request;
    changed.bindings[0].slot = 2;
    Expect(key != TranslationKeyOf(changed), "a changed binding slot keeps the key");
    changed = request;
    changed.sizeSlots = {3};
    Expect(key != TranslationKeyOf(changed), "a changed sizes slot keeps the key");
    changed = request;
    changed.fixedSubgroupSize = 0;
    Expect(key != TranslationKeyOf(changed), "a changed subgroup size keeps the key");
    changed = request;
    changed.languageMinor = 2;
    Expect(key != TranslationKeyOf(changed), "a changed language version keeps the key");
    changed = request;
    changed.points = true;
    Expect(key != TranslationKeyOf(changed), "a changed point flag keeps the key");
    changed = request;
    changed.inputs.push_back({1, 4, 32, false});
    Expect(key != TranslationKeyOf(changed), "an added input keeps the key");
    auto moved = request;
    moved.outputs.push_back({1, 4, 32, false});
    Expect(TranslationKeyOf(changed) != TranslationKeyOf(moved), "an input and an output share a key");
    const std::uint32_t first = 7;
    const std::uint32_t second = 8;
    const VkSpecializationMapEntry entry{5, 0, sizeof(std::uint32_t)};
    const VkSpecializationInfo one{1, &entry, sizeof(first), &first};
    const VkSpecializationInfo two{1, &entry, sizeof(second), &second};
    changed = request;
    changed.specialization = &one;
    const auto specialized = TranslationKeyOf(changed);
    Expect(key != specialized, "a specialization constant keeps the key");
    changed.specialization = &two;
    Expect(specialized != TranslationKeyOf(changed), "a changed specialization value keeps the key");
}

void TranslationsAreSavedAndLoaded(const std::vector<std::uint32_t>& words, const std::filesystem::path& directory) {
    const auto request = Request(words);
    const auto key = TranslationKeyOf(request);
    const auto path = TranslationPath(directory, key);
    const auto fresh = TranslateVulkanShader(request);
    Expect(fresh.workgroup == std::array<std::uint32_t, 3>{4, 2, 1}, "the test module's workgroup is not 4 by 2 by 1");
    ShaderTranslation loaded;
    Expect(!LoadTranslation(directory, key, loaded), "an empty directory holds a translation");
    Expect(Same(CachedTranslation(request, directory, false), fresh), "the first cached translation differs from a fresh one");
    Expect(std::filesystem::exists(path), "the first cached translation saved no file");
    Expect(LoadTranslation(directory, key, loaded) && Same(loaded, fresh), "the saved translation does not load as it was translated");
    Expect(Same(CachedTranslation(request, directory, true), fresh), "verifying an intact file fails");

    auto marked = fresh;
    marked.source += "\n";
    Expect(StoreTranslation(directory, key, marked), "a translation cannot be saved over another");
    Expect(Same(CachedTranslation(request, directory, false), marked), "a saved translation is translated again instead of loaded");
    bool refused = false;
    try {
        CachedTranslation(request, directory, true);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    Expect(refused, "verifying accepts a saved translation that differs from a fresh one");

    auto bytes = FileBytes(path);
    Expect(bytes.size() > 80, "the saved file is too short");
    bytes[bytes.size() - 6] ^= 0x55;
    WriteBytes(path, bytes);
    Expect(!LoadTranslation(directory, key, loaded), "a file with a changed byte loads");
    Expect(Same(CachedTranslation(request, directory, false), fresh), "a damaged file is not replaced by a fresh translation");
    Expect(LoadTranslation(directory, key, loaded) && Same(loaded, fresh), "the damaged file was not written again");

    bytes = FileBytes(path);
    bytes.resize(bytes.size() / 2);
    WriteBytes(path, bytes);
    Expect(!LoadTranslation(directory, key, loaded), "a truncated file loads");
    Expect(Same(CachedTranslation(request, directory, false), fresh), "a truncated file is not replaced by a fresh translation");

    auto other = request;
    other.entryPoint = "other";
    const auto otherPath = TranslationPath(directory, TranslationKeyOf(other));
    std::filesystem::create_directories(otherPath.parent_path());
    std::filesystem::copy_file(path, otherPath, std::filesystem::copy_options::overwrite_existing);
    Expect(!LoadTranslation(directory, TranslationKeyOf(other), loaded), "a file saved for one request loads for another");

    Expect(Same(CachedTranslation(request, {}, false), fresh), "a translation without a directory differs from a fresh one");
}

}

int main() {
    const auto directory = std::filesystem::temp_directory_path() / ("anyps5-metal-shader-cache-" + std::to_string(getpid()));
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    int result = 0;
    try {
        const auto words = Module();
        KeysFollowTheRequest(words);
        TranslationsAreSavedAndLoaded(words, directory);
        std::puts("metal shader cache: passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    std::filesystem::remove_all(directory, ignored);
    return result;
}
