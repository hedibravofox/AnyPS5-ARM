#ifndef CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_BUFFERFORMATINFO_HPP
#define CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_BUFFERFORMATINFO_HPP

#include "IntermediateRepresentation/IrMetadata/BufferFormat.hpp"
#include "PipelineSpecialization.hpp"
#include <array>
#include <cstdint>

namespace ShaderRecompiler {

enum class FormatComponentType {
    Unknown,
    Uint,
    Sint,
    Unorm,
    Snorm,
    Uscaled,
    Sscaled,
    Float,
};

struct BufferFormatInfo {
    IrBufferFormat format = IrBufferFormat::Invalid;
    FormatComponentType type = FormatComponentType::Unknown;
    std::uint32_t componentCount = 0;
    std::uint32_t byteSize = 0;
    std::uint32_t componentBits[4] = {};
    std::uint32_t componentBitOffset[4] = {};
    bool packedBitfield = false;
};

enum class FormattedSourceKind {
    Memory,
    Zero,
    One
};

struct FormattedSource {
    FormattedSourceKind kind = FormattedSourceKind::Zero;
    std::uint32_t component = 0;
};

[[nodiscard]] IrBufferFormat DecodeTBufferFormat(std::uint32_t dataFormat, std::uint32_t numberFormat);
[[nodiscard]] FormatComponentType GetFormatComponentType(IrBufferFormat format);
[[nodiscard]] bool IsSignedFormatComponent(FormatComponentType type);
[[nodiscard]] BufferFormatInfo GetFormatInfo(IrBufferFormat format);
[[nodiscard]] BufferFormatInfo GetImageFormatInfo(IrBufferFormat format);
[[nodiscard]] std::array<std::uint32_t, PipelineSpecialization::StoreQuantizeWords> StoreQuantizeValues(std::uint32_t code);
[[nodiscard]] FormattedSource ResolveFormattedSource(const BufferFormatInfo& info, std::uint32_t selector);
[[nodiscard]] std::uint32_t FormattedConstantBits(const BufferFormatInfo& info, FormattedSourceKind kind);
[[nodiscard]] std::uint32_t GetFormatComponentByteOffset(const BufferFormatInfo& info, std::uint32_t component);

}

#endif
