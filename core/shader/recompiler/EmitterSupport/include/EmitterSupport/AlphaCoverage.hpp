#ifndef CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_ALPHACOVERAGE_HPP
#define CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_ALPHACOVERAGE_HPP

#include "Optimization/ShaderStageInputInfo.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace ShaderRecompiler {

inline constexpr std::array<std::uint32_t, 4> SingleSampleDitherMasks{{0x00000000u, 0x01000001u, 0x01000101u, 0x01010101u}};
inline constexpr std::array<std::uint32_t, 8> SingleSampleRoundedDitherMasks{{0x00000000u, 0x00000001u, 0x00000001u, 0x01000001u, 0x01000001u, 0x01010001u, 0x01010001u, 0x01010101u}};
inline constexpr std::array<std::uint32_t, 8> TwoSampleDitherMasks{{
    0x00000000u, 0x02000002u, 0x01000201u, 0x01020201u, 0x01020101u, 0x03020103u, 0x03010303u, 0x03030303u,
    }};
inline constexpr std::array<std::uint32_t, 64> EightSampleDitherMasks{{
    0x00000000u, 0x00000010u, 0x00000004u, 0x10000004u, 0x10000002u, 0x10100002u, 0x04100002u, 0x04101002u,
    0x04101001u, 0x04101011u, 0x04041011u, 0x14041011u, 0x12041011u, 0x12141011u, 0x12140411u, 0x12141411u,
    0x12141411u, 0x12141431u, 0x12141415u, 0x32141415u, 0x32121415u, 0x32321415u, 0x16321415u, 0x16323415u,
    0x15323415u, 0x15323435u, 0x15163435u, 0x35163435u, 0x35163235u, 0x35363235u, 0x35361635u, 0x35363635u,
    0x35363635u, 0x35363675u, 0x3536363du, 0x7536363du, 0x75363637u, 0x75763637u, 0x3d763637u, 0x3d767637u,
    0x3d757637u, 0x3d757677u, 0x3d3d7677u, 0x7d3d7677u, 0x773d7677u, 0x777d7677u, 0x777d3e77u, 0x777d7e77u,
    0x777d7e77u, 0x777d7ef7u, 0x777d7e7fu, 0xf77d7e7fu, 0xf7777e7fu, 0xf7f77e7fu, 0x7ff77e7fu, 0x7ff7fe7fu,
    0x7ff7fd7fu, 0x7ff7fdffu, 0x7f7ffdffu, 0xff7ffdffu, 0xff7ff7ffu, 0xfffff7ffu, 0xffff7fffu, 0xffffffffu,
    }};

[[nodiscard]] inline std::span<const std::uint32_t> DitheredAlphaMasks(const ShaderPixelInputInfo& pixel) {
    if (pixel.psSingleSampleDither == SingleSampleDither::E701) return SingleSampleDitherMasks;
    if (pixel.psSingleSampleDither == SingleSampleDither::Rounded18701) return SingleSampleRoundedDitherMasks;
    if (pixel.psDitheredAlphaSamples == 2u) return TwoSampleDitherMasks;
    return EightSampleDitherMasks;
}

}

#endif
