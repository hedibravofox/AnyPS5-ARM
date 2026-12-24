#include "prx/libSceAgcDriver/Execution/include/MetalShaderCache.hpp"
#include "ShaderCacheDirectory.hpp"

#include <CommonCrypto/CommonDigest.h>
#include <zstd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace AgcDriver::Metal {

namespace {

constexpr std::uint64_t TranslationVersion = ANYPS5_MSL_TRANSLATION_VERSION;
constexpr std::uint32_t FileMagic = 0x4c534d41u;
constexpr std::uint32_t FileFormat = 1;
constexpr int PackLevel = 3;

static_assert(sizeof(ShaderRequest) == 256, "ShaderRequest changed: add the new field to TranslationKeyOf");
static_assert(sizeof(ShaderBinding) == 24, "ShaderBinding changed: add the new field to TranslationKeyOf");
static_assert(sizeof(InterfaceVariable) == 16, "InterfaceVariable changed: add the new field to TranslationKeyOf");
static_assert(sizeof(TessellationModes) == 20, "TessellationModes changed: add the new field to TranslationKeyOf");
static_assert(sizeof(ShaderTranslation) == 64, "ShaderTranslation changed: add the new field to the saved file");

struct FileHeader {
    std::uint32_t magic = FileMagic;
    std::uint32_t format = FileFormat;
    TranslationKey key{};
    std::array<std::uint32_t, 3> workgroup{};
    std::uint32_t entryBytes = 0;
    std::uint32_t sourceBytes = 0;
    std::uint32_t packedBytes = 0;
};

static_assert(sizeof(FileHeader) == 64);

class Digest {
public:
    Digest() {
        CC_SHA256_Init(&context);
    }

    void Bytes(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        constexpr std::size_t largest = std::size_t{1} << 30u;
        while (size != 0) {
            const auto chunk = std::min(size, largest);
            CC_SHA256_Update(&context, bytes, static_cast<CC_LONG>(chunk));
            bytes += chunk;
            size -= chunk;
        }
    }

    template<typename TValue>
    void Value(TValue value) {
        static_assert(std::is_integral_v<TValue> || std::is_enum_v<TValue>);
        const auto wide = static_cast<std::uint64_t>(value);
        Bytes(&wide, sizeof(wide));
    }

    void Text(const std::string& text) {
        Value(text.size());
        Bytes(text.data(), text.size());
    }

    void Interface(const std::vector<InterfaceVariable>& variables) {
        Value(variables.size());
        for (const auto& variable : variables) {
            Value(variable.location);
            Value(variable.vecsize);
            Value(variable.width);
            Value(variable.patch);
        }
    }

    TranslationKey Finish() {
        TranslationKey key;
        CC_SHA256_Final(key.data(), &context);
        return key;
    }

private:
    CC_SHA256_CTX context;
};

std::string Hex(std::span<const std::uint8_t> bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        text.push_back(digits[byte >> 4u]);
        text.push_back(digits[byte & 15u]);
    }
    return text;
}

bool Same(const ShaderTranslation& left, const ShaderTranslation& right) {
    return left.source == right.source && left.entryPoint == right.entryPoint && left.workgroup == right.workgroup;
}

}

TranslationKey TranslationKeyOf(const ShaderRequest& request) {
    Digest digest;
    digest.Value(TranslationVersion);
    digest.Value(FileFormat);
    digest.Value(request.spirv.size());
    digest.Bytes(request.spirv.data(), request.spirv.size_bytes());
    digest.Text(request.entryPoint);
    digest.Value(request.stage);
    digest.Value(request.bindings.size());
    for (const auto& binding : request.bindings) {
        digest.Value(binding.set);
        digest.Value(binding.binding);
        digest.Value(binding.count);
        digest.Value(binding.type);
        digest.Value(binding.slot);
        digest.Value(binding.immutable);
    }
    digest.Value(request.setCount);
    const std::uint32_t constants = request.specialization == nullptr ? 0u : request.specialization->mapEntryCount;
    digest.Value(constants);
    for (std::uint32_t i = 0; i < constants; ++i) {
        const auto& entry = request.specialization->pMapEntries[i];
        digest.Value(entry.constantID);
        digest.Value(entry.size);
        digest.Bytes(static_cast<const std::uint8_t*>(request.specialization->pData) + entry.offset, entry.size);
    }
    digest.Value(request.clipNegativeOneToOne);
    digest.Value(request.rasterizationDisabled);
    digest.Value(request.sampleRate);
    digest.Value(request.sampleMask);
    digest.Value(request.sizeSlots.size());
    for (const auto slot : request.sizeSlots) digest.Value(slot);
    digest.Value(request.fixedSubgroupSize);
    digest.Value(request.languageMinor);
    digest.Value(request.depthAttachment);
    digest.Value(request.stencilAttachment);
    digest.Value(request.points);
    digest.Value(request.tessellation);
    digest.Value(request.indexBytes);
    digest.Interface(request.inputs);
    digest.Interface(request.outputs);
    digest.Value(request.keptBuiltins.size());
    for (const auto builtin : request.keptBuiltins) digest.Value(builtin);
    digest.Value(request.modes.domain);
    digest.Value(request.modes.spacing);
    digest.Value(request.modes.order);
    digest.Value(request.modes.pointMode);
    digest.Value(request.modes.outputVertices);
    digest.Value(request.pulledAttributes.size());
    for (const auto& attribute : request.pulledAttributes) {
        digest.Value(attribute.location);
        digest.Value(attribute.buffer);
        digest.Value(attribute.offset);
        digest.Value(attribute.stride);
        digest.Value(attribute.perInstance);
        digest.Value(attribute.format);
    }
    return digest.Finish();
}

std::filesystem::path TranslationCacheDirectory() {
    if (std::getenv("APS5_NO_MSL_CACHE") != nullptr) return {};
    const auto root = ShaderRecompiler::ShaderCacheDirectory();
    if (root.empty()) return {};
    char version[17];
    std::snprintf(version, sizeof(version), "%016llx", static_cast<unsigned long long>(TranslationVersion));
    return root / "msl" / version;
}

std::filesystem::path TranslationPath(const std::filesystem::path& directory, const TranslationKey& key) {
    const auto name = Hex(key);
    return directory / name.substr(0, 2) / (name + ".msl");
}

bool LoadTranslation(const std::filesystem::path& directory, const TranslationKey& key, ShaderTranslation& translation) {
    std::vector<std::byte> bytes;
    if (!ShaderRecompiler::ReadWholeFile(TranslationPath(directory, key), bytes) || bytes.size() < sizeof(FileHeader)) return false;
    FileHeader header;
    std::memcpy(&header, bytes.data(), sizeof(header));
    if (header.magic != FileMagic || header.format != FileFormat || header.key != key) return false;
    const std::size_t body = bytes.size() - sizeof(header);
    if (header.entryBytes > body || header.packedBytes != body - header.entryBytes) return false;
    const auto* entry = reinterpret_cast<const char*>(bytes.data() + sizeof(header));
    const auto* packed = entry + header.entryBytes;
    if (ZSTD_getFrameContentSize(packed, header.packedBytes) != header.sourceBytes) return false;
    std::string source(header.sourceBytes, '\0');
    const auto unpacked = ZSTD_decompress(source.data(), source.size(), packed, header.packedBytes);
    if (ZSTD_isError(unpacked) != 0 || unpacked != source.size()) return false;
    translation.source = std::move(source);
    translation.entryPoint.assign(entry, header.entryBytes);
    translation.workgroup = header.workgroup;
    return true;
}

bool StoreTranslation(const std::filesystem::path& directory, const TranslationKey& key, const ShaderTranslation& translation) {
    constexpr std::size_t largest = std::numeric_limits<std::uint32_t>::max();
    if (translation.source.size() > largest || translation.entryPoint.size() > largest) return false;
    FileHeader header;
    header.key = key;
    header.workgroup = translation.workgroup;
    header.entryBytes = static_cast<std::uint32_t>(translation.entryPoint.size());
    header.sourceBytes = static_cast<std::uint32_t>(translation.source.size());
    const std::size_t prefix = sizeof(header) + translation.entryPoint.size();
    std::vector<std::byte> bytes(prefix + ZSTD_compressBound(translation.source.size()));
    ZSTD_CCtx* context = ZSTD_createCCtx();
    if (context == nullptr) return false;
    ZSTD_CCtx_setParameter(context, ZSTD_c_compressionLevel, PackLevel);
    ZSTD_CCtx_setParameter(context, ZSTD_c_checksumFlag, 1);
    const auto packed = ZSTD_compress2(context, bytes.data() + prefix, bytes.size() - prefix, translation.source.data(), translation.source.size());
    ZSTD_freeCCtx(context);
    if (ZSTD_isError(packed) != 0 || packed > largest) return false;
    header.packedBytes = static_cast<std::uint32_t>(packed);
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + sizeof(header), translation.entryPoint.data(), translation.entryPoint.size());
    bytes.resize(prefix + packed);
    return ShaderRecompiler::WriteFileAtomically(TranslationPath(directory, key), bytes);
}

ShaderTranslation CachedTranslation(const ShaderRequest& request, const std::filesystem::path& directory, bool verified) {
    if (directory.empty()) return TranslateVulkanShader(request);
    const auto key = TranslationKeyOf(request);
    ShaderTranslation saved;
    const bool loaded = LoadTranslation(directory, key, saved);
    if (loaded && !verified) return saved;
    auto translation = TranslateVulkanShader(request);
    if (loaded) {
        if (!Same(saved, translation)) throw std::runtime_error("Metal backend: the saved MSL in " + TranslationPath(directory, key).string() + " differs from a fresh translation of the same shader");
        return translation;
    }
    StoreTranslation(directory, key, translation);
    return translation;
}

ShaderTranslation CachedTranslation(const ShaderRequest& request) {
    static const auto& directory = *new std::filesystem::path(TranslationCacheDirectory());
    static const bool verified = std::getenv("APS5_VERIFY_MSL_CACHE") != nullptr;
    return CachedTranslation(request, directory, verified);
}

}
