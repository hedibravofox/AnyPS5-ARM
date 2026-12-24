#include "prx/libSceAgcDriver/Execution/include/VulkanDevice.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Draw.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "VulkanTestDevice.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <span>
#include <string>

namespace {

using namespace ShaderRecompiler;
using AgcDriver::Graphics::Require;

struct Row {
    std::array<std::uint32_t, 9> input;
    std::array<std::array<std::uint32_t, 3>, 8> expected;
};

constexpr std::array<const char*, 8> ModeNames{"IEEE=0 f32-flush f16-flush", "IEEE=0 f32-flush f16-keep", "IEEE=0 f32-keep f16-flush", "IEEE=0 f32-keep f16-keep",
    "IEEE=1 f32-flush f16-flush", "IEEE=1 f32-flush f16-keep", "IEEE=1 f32-keep f16-flush", "IEEE=1 f32-keep f16-keep"};
constexpr std::uint32_t Flush32 = InterpolationFlush32 | InterpolationFlushResult32;
constexpr std::uint32_t Flush16 = InterpolationFlush16 | InterpolationFlushResult16;
constexpr std::array<std::uint32_t, 8> ModeFlags{
    Flush32 | Flush16, Flush32, Flush16, 0u,
    InterpolationQuiet | Flush32 | Flush16, InterpolationQuiet | Flush32, InterpolationQuiet | Flush16, InterpolationQuiet};

constexpr std::uint32_t DenormalFlags(std::uint32_t ieee, std::uint32_t denorm32, std::uint32_t denorm16) {
    return (ieee != 0u ? InterpolationQuiet : 0u) | ((denorm32 & 1u) == 0u ? InterpolationFlush32 : 0u) | ((denorm32 & 2u) == 0u ? InterpolationFlushResult32 : 0u)
        | ((denorm16 & 1u) == 0u ? InterpolationFlush16 : 0u) | ((denorm16 & 2u) == 0u ? InterpolationFlushResult16 : 0u);
}
constexpr std::array<const char*, 3> OpNames{"v_interp_p1ll_f16", "v_interp_p2_f16", "v_interp_p1lv_f16"};

constexpr std::array<Row, 32> Rows{{
    {{0x33800000u, 0x7fa00000u, 0x43000000u, 0x33800000u, 0x4f000000u, 0xabcd0001u, 0x33800000u, 0x7fa00000u, 0x33800000u}, {{{0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00005800u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00005800u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00005800u, 0x7fe00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00005800u, 0x7fe00000u}}}},
    {{0xbf800000u, 0x00000001u, 0x7fa00000u, 0xbf800000u, 0x477ff000u, 0xabcd8200u, 0xbf800000u, 0x00000001u, 0xb8000000u}, {{{0x7fa00000u, 0x0000fc00u, 0x80000000u}, {0x7fa00000u, 0x0000fc00u, 0xb8000000u}, {0x7fa00000u, 0x0000fc00u, 0x80000001u}, {0x7fa00000u, 0x0000fc00u, 0xb8000000u}, {0x7fe00000u, 0x0000fc00u, 0x80000000u}, {0x7fe00000u, 0x0000fc00u, 0xb8000000u}, {0x7fe00000u, 0x0000fc00u, 0x80000001u}, {0x7fe00000u, 0x0000fc00u, 0xb8000000u}}}},
    {{0x33800000u, 0x7fa00000u, 0xff800000u, 0x33800000u, 0x7f7fffffu, 0xabcdbc00u, 0x33800000u, 0x7fa00000u, 0xbf800000u}, {{{0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00007c00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00007c00u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00007c00u, 0x7fe00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00007c00u, 0x7fe00000u}}}},
    {{0xb8000000u, 0x7fa00000u, 0x80000000u, 0xb8000000u, 0x7f7fffffu, 0xabcdbc00u, 0xb8000000u, 0x7fa00000u, 0xbf800000u}, {{{0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0x33800000u, 0xff800000u, 0xff800000u, 0x33800000u, 0x7f800000u, 0xabcd0000u, 0x33800000u, 0xff800000u, 0x00000000u}, {{{0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xff800000u, 0x00007c00u, 0xff800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xff800000u, 0x00007c00u, 0xff800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xff800000u, 0x00007c00u, 0xff800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xff800000u, 0x00007c00u, 0xff800000u}}}},
    {{0x33800000u, 0x7f800000u, 0xffc02000u, 0x33800000u, 0x47800000u, 0xabcd8000u, 0x33800000u, 0x7f800000u, 0x80000000u}, {{{0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc02000u, 0x00001c00u, 0x7f800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc02000u, 0x00001c00u, 0x7f800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc02000u, 0x00001c00u, 0x7f800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc02000u, 0x00001c00u, 0x7f800000u}}}},
    {{0xb8000000u, 0x477ff000u, 0x00000000u, 0xb8000000u, 0x4f000000u, 0xabcd5800u, 0xb8000000u, 0x477ff000u, 0x43000000u}, {{{0x00000000u, 0x00008000u, 0x43000000u}, {0xbffff000u, 0x0000fc00u, 0x42fc0040u}, {0x00000000u, 0x00008000u, 0x43000000u}, {0xbffff000u, 0x0000fc00u, 0x42fc0040u}, {0x00000000u, 0x00008000u, 0x43000000u}, {0xbffff000u, 0x0000fc00u, 0x42fc0040u}, {0x00000000u, 0x00008000u, 0x43000000u}, {0xbffff000u, 0x0000fc00u, 0x42fc0040u}}}},
    {{0x33800000u, 0x7fa00000u, 0x477fe000u, 0x33800000u, 0x47800000u, 0xabcd7d00u, 0x33800000u, 0x7fa00000u, 0x7fa00000u}, {{{0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00001c00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00001c00u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00001c00u, 0x7fe00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00001c00u, 0x7fe00000u}}}},
    {{0xb8000000u, 0x47800000u, 0x7fa00000u, 0xb8000000u, 0x7f7fffffu, 0xabcd7bffu, 0xb8000000u, 0x47800000u, 0x477fe000u}, {{{0x7fa00000u, 0x00008000u, 0x477fe000u}, {0x7fa00000u, 0x0000fc00u, 0x477fde00u}, {0x7fa00000u, 0x00008000u, 0x477fe000u}, {0x7fa00000u, 0x0000fc00u, 0x477fde00u}, {0x7fe00000u, 0x00008000u, 0x477fe000u}, {0x7fe00000u, 0x0000fc00u, 0x477fde00u}, {0x7fe00000u, 0x00008000u, 0x477fe000u}, {0x7fe00000u, 0x0000fc00u, 0x477fde00u}}}},
    {{0x33800000u, 0xff800000u, 0xbf800000u, 0x33800000u, 0x3f800000u, 0xabcd7bffu, 0x33800000u, 0xff800000u, 0x477fe000u}, {{{0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00000001u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00000001u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00000001u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00000001u, 0xff800000u}}}},
    {{0xb8000000u, 0x477ff000u, 0x33800000u, 0xb8000000u, 0x3f800000u, 0xabcd8200u, 0xb8000000u, 0x477ff000u, 0xb8000000u}, {{{0x00000000u, 0x00008000u, 0x80000000u}, {0xbffff000u, 0x00008200u, 0xbffff100u}, {0x00000000u, 0x00008000u, 0x80000000u}, {0xbffff000u, 0x00008200u, 0xbffff100u}, {0x00000000u, 0x00008000u, 0x80000000u}, {0xbffff000u, 0x00008200u, 0xbffff100u}, {0x00000000u, 0x00008000u, 0x80000000u}, {0xbffff000u, 0x00008200u, 0xbffff100u}}}},
    {{0x33800000u, 0x7fa00000u, 0xb8000000u, 0x33800000u, 0xff800000u, 0xabcd7bffu, 0x33800000u, 0x7fa00000u, 0x477fe000u}, {{{0x7fa00000u, 0x0000fe00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fe00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x0000fe00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fe00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0xff800000u, 0x00000001u, 0x43000000u, 0xff800000u, 0x47800000u, 0xabcd7d00u, 0xff800000u, 0x00000001u, 0x7fa00000u}, {{{0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xff800000u, 0x0000fc00u, 0x7fa00000u}, {0xff800000u, 0x0000fc00u, 0x7fa00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xff800000u, 0x0000fc00u, 0x7fe00000u}, {0xff800000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0x7f800000u, 0x7fa00000u, 0x33800000u, 0x7f800000u, 0x80400000u, 0xabcd3c00u, 0x7f800000u, 0x7fa00000u, 0x3f800000u}, {{{0x7fa00000u, 0x0000fe00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fe00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x0000fe00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fe00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0x3f800000u, 0x00000001u, 0x7fa00000u, 0x3f800000u, 0xff800000u, 0xabcd0001u, 0x3f800000u, 0x00000001u, 0x33800000u}, {{{0x7fa00000u, 0x0000fc00u, 0x00000000u}, {0x7fa00000u, 0x0000fc00u, 0x33800000u}, {0x7fa00000u, 0x0000fc00u, 0x00000001u}, {0x7fa00000u, 0x0000fc00u, 0x33800000u}, {0x7fe00000u, 0x0000fc00u, 0x00000000u}, {0x7fe00000u, 0x0000fc00u, 0x33800000u}, {0x7fe00000u, 0x0000fc00u, 0x00000001u}, {0x7fe00000u, 0x0000fc00u, 0x33800000u}}}},
    {{0xb8000000u, 0x7fa00000u, 0x33800000u, 0xb8000000u, 0x4f000000u, 0xabcd7e00u, 0xb8000000u, 0x7fa00000u, 0x7fc00000u}, {{{0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0xff800000u, 0x80400000u, 0x43000000u, 0xff800000u, 0x477ff000u, 0xabcd7d00u, 0xff800000u, 0x80400000u, 0x7fa00000u}, {{{0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7fa00000u}, {0x7f800000u, 0x0000fc00u, 0x7fa00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7fe00000u}, {0x7f800000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0x33800000u, 0x4f000000u, 0x3f800000u, 0x33800000u, 0x47800000u, 0xabcdbc00u, 0x33800000u, 0x4f000000u, 0xbf800000u}, {{{0x3f800000u, 0x00008000u, 0xbf800000u}, {0x43010000u, 0x00001c00u, 0x42fe0000u}, {0x3f800000u, 0x00008000u, 0xbf800000u}, {0x43010000u, 0x00001c00u, 0x42fe0000u}, {0x3f800000u, 0x00008000u, 0xbf800000u}, {0x43010000u, 0x00001c00u, 0x42fe0000u}, {0x3f800000u, 0x00008000u, 0xbf800000u}, {0x43010000u, 0x00001c00u, 0x42fe0000u}}}},
    {{0x7f800000u, 0x00000001u, 0x3f800000u, 0x7f800000u, 0x80400000u, 0xabcd5800u, 0x7f800000u, 0x00000001u, 0x43000000u}, {{{0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}}}},
    {{0x33800000u, 0x7fa00000u, 0x7fc00000u, 0x33800000u, 0x3f800000u, 0xabcd7d00u, 0x33800000u, 0x7fa00000u, 0x7fa00000u}, {{{0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00000001u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00000001u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00000001u, 0x7fe00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00000001u, 0x7fe00000u}}}},
    {{0xb8000000u, 0x7fa00000u, 0x477fe000u, 0xb8000000u, 0x3f800000u, 0xabcd0000u, 0xb8000000u, 0x7fa00000u, 0x00000000u}, {{{0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00008200u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fa00000u, 0x00008200u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00008200u, 0x7fe00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00008200u, 0x7fe00000u}}}},
    {{0x33800000u, 0x4f000000u, 0x7fa00000u, 0x33800000u, 0x477ff000u, 0xabcd8000u, 0x33800000u, 0x4f000000u, 0x80000000u}, {{{0x7fa00000u, 0x00008000u, 0x00000000u}, {0x7fa00000u, 0x00001bffu, 0x43000000u}, {0x7fa00000u, 0x00008000u, 0x00000000u}, {0x7fa00000u, 0x00001bffu, 0x43000000u}, {0x7fe00000u, 0x00008000u, 0x00000000u}, {0x7fe00000u, 0x00001bffu, 0x43000000u}, {0x7fe00000u, 0x00008000u, 0x00000000u}, {0x7fe00000u, 0x00001bffu, 0x43000000u}}}},
    {{0xb8000000u, 0x7f800000u, 0x00000000u, 0xb8000000u, 0x3f800000u, 0xabcd7bffu, 0xb8000000u, 0x7f800000u, 0x477fe000u}, {{{0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00008200u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00008200u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00008200u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00008200u, 0xff800000u}}}},
    {{0xb8000000u, 0x477ff000u, 0x33800000u, 0xb8000000u, 0xff800000u, 0xabcd0001u, 0xb8000000u, 0x477ff000u, 0x33800000u}, {{{0x00000000u, 0x0000fe00u, 0x00000000u}, {0xbffff000u, 0x00007c00u, 0xbffff000u}, {0x00000000u, 0x0000fe00u, 0x00000000u}, {0xbffff000u, 0x00007c00u, 0xbffff000u}, {0x00000000u, 0x0000fe00u, 0x00000000u}, {0xbffff000u, 0x00007c00u, 0xbffff000u}, {0x00000000u, 0x0000fe00u, 0x00000000u}, {0xbffff000u, 0x00007c00u, 0xbffff000u}}}},
    {{0xb8000000u, 0x00000000u, 0x7fc00000u, 0xb8000000u, 0x7f7fffffu, 0xabcd8200u, 0xb8000000u, 0x00000000u, 0xb8000000u}, {{{0x7fc00000u, 0x00008000u, 0x80000000u}, {0x7fc00000u, 0x0000fc00u, 0xb8000000u}, {0x7fc00000u, 0x00008000u, 0x80000000u}, {0x7fc00000u, 0x0000fc00u, 0xb8000000u}, {0x7fc00000u, 0x00008000u, 0x80000000u}, {0x7fc00000u, 0x0000fc00u, 0xb8000000u}, {0x7fc00000u, 0x00008000u, 0x80000000u}, {0x7fc00000u, 0x0000fc00u, 0xb8000000u}}}},
    {{0xffc02000u, 0x00000001u, 0x7f800000u, 0xffc02000u, 0x7fa00000u, 0xabcd0000u, 0xffc02000u, 0x00000001u, 0x00000000u}, {{{0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}}}},
    {{0xffc02000u, 0x80400000u, 0x3f800000u, 0xffc02000u, 0x47800000u, 0xabcdfe01u, 0xffc02000u, 0x80400000u, 0xffc02000u}, {{{0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}}}},
    {{0x7fa00000u, 0x4f000000u, 0x3f800000u, 0x7fa00000u, 0x7fc00000u, 0xabcdfc00u, 0x7fa00000u, 0x4f000000u, 0xff800000u}, {{{0x7fa00000u, 0x00007f00u, 0x7fa00000u}, {0x7fa00000u, 0x00007f00u, 0x7fa00000u}, {0x7fa00000u, 0x00007f00u, 0x7fa00000u}, {0x7fa00000u, 0x00007f00u, 0x7fa00000u}, {0x7fe00000u, 0x00007f00u, 0x7fe00000u}, {0x7fe00000u, 0x00007f00u, 0x7fe00000u}, {0x7fe00000u, 0x00007f00u, 0x7fe00000u}, {0x7fe00000u, 0x00007f00u, 0x7fe00000u}}}},
    {{0x7f800000u, 0x00000001u, 0xff800000u, 0x7f800000u, 0x477ff000u, 0xabcd7e00u, 0x7f800000u, 0x00000001u, 0x7fc00000u}, {{{0xffc00000u, 0x00007c00u, 0xffc00000u}, {0xffc00000u, 0x00007c00u, 0xffc00000u}, {0xffc00000u, 0x00007c00u, 0x7fc00000u}, {0xffc00000u, 0x00007c00u, 0x7fc00000u}, {0xffc00000u, 0x00007c00u, 0xffc00000u}, {0xffc00000u, 0x00007c00u, 0xffc00000u}, {0xffc00000u, 0x00007c00u, 0x7fc00000u}, {0xffc00000u, 0x00007c00u, 0x7fc00000u}}}},
    {{0xffc02000u, 0x80400000u, 0xb8000000u, 0xffc02000u, 0x00000000u, 0xabcd7c00u, 0xffc02000u, 0x80400000u, 0x7f800000u}, {{{0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}, {0xffc02000u, 0x0000fe01u, 0xffc02000u}}}},
    {{0x7f800000u, 0xffc00001u, 0x7fa00000u, 0x7f800000u, 0xff800000u, 0xabcd0000u, 0x7f800000u, 0xffc00001u, 0x00000000u}, {{{0xffc00001u, 0x0000fc00u, 0xffc00001u}, {0xffc00001u, 0x0000fc00u, 0xffc00001u}, {0xffc00001u, 0x0000fc00u, 0xffc00001u}, {0xffc00001u, 0x0000fc00u, 0xffc00001u}, {0xffc00001u, 0x0000fc00u, 0xffc00001u}, {0xffc00001u, 0x0000fc00u, 0xffc00001u}, {0xffc00001u, 0x0000fc00u, 0xffc00001u}, {0xffc00001u, 0x0000fc00u, 0xffc00001u}}}},
    {{0x80000000u, 0x7f800000u, 0x43000000u, 0x80000000u, 0x3f800000u, 0xabcd0000u, 0x80000000u, 0x7f800000u, 0x00000000u}, {{{0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}}}},
}};

constexpr std::array<const char*, 8> SplitModeNames{"IEEE=0 denorm32=1 denorm16=3 round16=0", "IEEE=0 denorm32=2 denorm16=3 round16=0", "IEEE=0 denorm32=3 denorm16=1 round16=0", "IEEE=0 denorm32=3 denorm16=2 round16=0", "IEEE=1 denorm32=1 denorm16=2 round16=0", "IEEE=1 denorm32=2 denorm16=1 round16=1", "IEEE=0 denorm32=2 denorm16=1 round16=2", "IEEE=1 denorm32=1 denorm16=2 round16=3"};
constexpr std::array<std::uint32_t, 8> SplitModeFlags{DenormalFlags(0u, 1u, 3u), DenormalFlags(0u, 2u, 3u), DenormalFlags(0u, 3u, 1u), DenormalFlags(0u, 3u, 2u), DenormalFlags(1u, 1u, 2u), DenormalFlags(1u, 2u, 1u) | (1u << InterpolationRound16Shift), DenormalFlags(0u, 2u, 1u) | (2u << InterpolationRound16Shift), DenormalFlags(1u, 1u, 2u) | (3u << InterpolationRound16Shift)};

constexpr std::array<Row, 32> SplitRows{{
    {{0x477fe000u, 0x00400000u, 0x00000000u, 0xc77fe000u, 0x00400000u, 0x00000000u, 0x477fe000u, 0x00400000u, 0x00000000u}, {{{0x07ffe000u, 0x00008000u, 0x07ffe000u}, {0x00000000u, 0x00000000u, 0x00000000u}, {0x07ffe000u, 0x00008000u, 0x07ffe000u}, {0x07ffe000u, 0x00008000u, 0x07ffe000u}, {0x07ffe000u, 0x00008000u, 0x07ffe000u}, {0x00000000u, 0x00000000u, 0x00000000u}, {0x00000000u, 0x00008000u, 0x00000000u}, {0x07ffe000u, 0x00008000u, 0x07ffe000u}}}},
    {{0x38800000u, 0x03800000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x80400000u, 0x38800000u, 0x03800000u, 0x00000000u}, {{{0x00000000u, 0x00008000u, 0x00000000u}, {0x00008000u, 0x00000000u, 0x00008000u}, {0x00008000u, 0x00008000u, 0x00008000u}, {0x00008000u, 0x00008000u, 0x00008000u}, {0x00000000u, 0x00008000u, 0x00000000u}, {0x00008000u, 0x00000000u, 0x00008000u}, {0x00008000u, 0x00008000u, 0x00008000u}, {0x00000000u, 0x00008000u, 0x00000000u}}}},
    {{0x33800000u, 0x40000000u, 0x3f800000u, 0x33800000u, 0x44800000u, 0x00000000u, 0x33800000u, 0x40000000u, 0x3f800000u}, {{{0x3f800001u, 0x00000400u, 0x3f800001u}, {0x3f800001u, 0x00000400u, 0x3f800001u}, {0x3f800001u, 0x00000400u, 0x3f800001u}, {0x3f800000u, 0x00000000u, 0x3f800000u}, {0x3f800000u, 0x00000000u, 0x3f800000u}, {0x3f800001u, 0x00000400u, 0x3f800001u}, {0x3f800001u, 0x00000400u, 0x3f800001u}, {0x3f800000u, 0x00000000u, 0x3f800000u}}}},
    {{0x00000000u, 0x00000000u, 0x33800000u, 0x38800000u, 0x3f000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x33800000u}, {{{0x33800000u, 0x00000200u, 0x33800000u}, {0x33800000u, 0x00000200u, 0x33800000u}, {0x33800000u, 0x00000000u, 0x33800000u}, {0x00000000u, 0x00000200u, 0x00000000u}, {0x00000000u, 0x00000200u, 0x00000000u}, {0x33800000u, 0x00000000u, 0x33800000u}, {0x33800000u, 0x00000000u, 0x33800000u}, {0x00000000u, 0x00000200u, 0x00000000u}}}},
    {{0xc77fe000u, 0x00400000u, 0x80000000u, 0x3f800000u, 0x3f800000u, 0x30800000u, 0x38800000u, 0x83800000u, 0x00000000u}, {{{0x87ffe000u, 0x00003c00u, 0x80000000u}, {0x80000000u, 0x00003c00u, 0x80008000u}, {0x87ffe000u, 0x00003c00u, 0x80008000u}, {0x87ffe000u, 0x00003c00u, 0x80008000u}, {0x87ffe000u, 0x00003c00u, 0x80000000u}, {0x80000000u, 0x00003c01u, 0x80008000u}, {0x80000000u, 0x00003c00u, 0x80008000u}, {0x87ffe000u, 0x00003c00u, 0x80000000u}}}},
    {{0xb3800000u, 0x40800000u, 0x3f800000u, 0x38800000u, 0x3f000010u, 0x00000000u, 0x00000000u, 0x00000000u, 0xb3800000u}, {{{0x3f7ffffcu, 0x00000200u, 0xb3800000u}, {0x3f7ffffcu, 0x00000200u, 0xb3800000u}, {0x3f7ffffcu, 0x00000000u, 0xb3800000u}, {0x3f800000u, 0x00000200u, 0x00000000u}, {0x3f800000u, 0x00000200u, 0x00000000u}, {0x3f7ffffcu, 0x00000000u, 0xb3800000u}, {0x3f7ffffcu, 0x00000000u, 0xb3800000u}, {0x3f800000u, 0x00000200u, 0x00000000u}}}},
    {{0x38800000u, 0x01000000u, 0x00000000u, 0xb8800000u, 0x3f000010u, 0x00000000u, 0x477fe000u, 0x80400000u, 0x00000000u}, {{{0x00000000u, 0x00008200u, 0x87ffe000u}, {0x00000400u, 0x00008200u, 0x00000000u}, {0x00000400u, 0x00008000u, 0x87ffe000u}, {0x00000400u, 0x00008200u, 0x87ffe000u}, {0x00000000u, 0x00008200u, 0x87ffe000u}, {0x00000400u, 0x00008000u, 0x00000000u}, {0x00000400u, 0x00008000u, 0x00000000u}, {0x00000000u, 0x00008200u, 0x87ffe000u}}}},
    {{0x3f800000u, 0x3f800000u, 0xbf800000u, 0x3f800000u, 0x3f800000u, 0xbf800000u, 0x3f800000u, 0x3f800000u, 0xbf800000u}, {{{0x00000000u, 0x00000000u, 0x00000000u}, {0x00000000u, 0x00000000u, 0x00000000u}, {0x00000000u, 0x00000000u, 0x00000000u}, {0x00000000u, 0x00000000u, 0x00000000u}, {0x00000000u, 0x00000000u, 0x00000000u}, {0x00000000u, 0x00000000u, 0x00000000u}, {0x00000000u, 0x00008000u, 0x00000000u}, {0x00000000u, 0x00000000u, 0x00000000u}}}},
    {{0xc77fe000u, 0x80400000u, 0x00000000u, 0x3f800000u, 0x00400000u, 0x3f800000u, 0xc77fe000u, 0x80400000u, 0x00000000u}, {{{0x07ffe000u, 0x00003c00u, 0x07ffe000u}, {0x00000000u, 0x00003c00u, 0x00000000u}, {0x07ffe000u, 0x00003c00u, 0x07ffe000u}, {0x07ffe000u, 0x00003c00u, 0x07ffe000u}, {0x07ffe000u, 0x00003c00u, 0x07ffe000u}, {0x00000000u, 0x00003c00u, 0x00000000u}, {0x00000000u, 0x00003c00u, 0x00000000u}, {0x07ffe000u, 0x00003c00u, 0x07ffe000u}}}},
    {{0xb8800000u, 0x03800000u, 0x80000000u, 0x3f800000u, 0x3f800000u, 0x00000001u, 0xb8800000u, 0x83800000u, 0x80000000u}, {{{0x80000000u, 0x00003c00u, 0x00000000u}, {0x80008000u, 0x00003c00u, 0x00008000u}, {0x80008000u, 0x00003c00u, 0x00008000u}, {0x80008000u, 0x00003c00u, 0x00008000u}, {0x80000000u, 0x00003c00u, 0x00000000u}, {0x80008000u, 0x00003c00u, 0x00008000u}, {0x80008000u, 0x00003c00u, 0x00008000u}, {0x80000000u, 0x00003c00u, 0x00000000u}}}},
    {{0xb3800000u, 0x40000000u, 0xbf800000u, 0x33800000u, 0x49800000u, 0x00000000u, 0xb3800000u, 0x40000000u, 0xbf800000u}, {{{0xbf800001u, 0x00002c00u, 0xbf800001u}, {0xbf800001u, 0x00002c00u, 0xbf800001u}, {0xbf800001u, 0x00002c00u, 0xbf800001u}, {0xbf800000u, 0x00000000u, 0xbf800000u}, {0xbf800000u, 0x00000000u, 0xbf800000u}, {0xbf800001u, 0x00002c00u, 0xbf800001u}, {0xbf800001u, 0x00002c00u, 0xbf800001u}, {0xbf800000u, 0x00000000u, 0xbf800000u}}}},
    {{0x00000000u, 0x00000000u, 0xb3800000u, 0xb8800000u, 0x3f000000u, 0x80000000u, 0x00000000u, 0x00000000u, 0x33800000u}, {{{0xb3800000u, 0x00008200u, 0x33800000u}, {0xb3800000u, 0x00008200u, 0x33800000u}, {0xb3800000u, 0x00008000u, 0x33800000u}, {0x00000000u, 0x00008200u, 0x00000000u}, {0x00000000u, 0x00008200u, 0x00000000u}, {0xb3800000u, 0x00008000u, 0x33800000u}, {0xb3800000u, 0x00008000u, 0x33800000u}, {0x00000000u, 0x00008200u, 0x00000000u}}}},
    {{0x33800000u, 0x7fa00000u, 0x43000000u, 0x33800000u, 0x4f000000u, 0xabcd0001u, 0x33800000u, 0x7fa00000u, 0x33800000u}, {{{0x7fa00000u, 0x00005800u, 0x7fa00000u}, {0x7fa00000u, 0x00005800u, 0x7fa00000u}, {0x7fa00000u, 0x00005800u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00005800u, 0x7fe00000u}, {0x7fa00000u, 0x000057ffu, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}}}},
    {{0xbf800000u, 0x00000001u, 0x7fa00000u, 0xbf800000u, 0x477ff000u, 0xabcd8200u, 0xbf800000u, 0x00000001u, 0xb8000000u}, {{{0x7fa00000u, 0x0000fc00u, 0xb8000000u}, {0x7fa00000u, 0x0000fc00u, 0xb8000000u}, {0x7fa00000u, 0x0000fc00u, 0xb8000000u}, {0x7fa00000u, 0x0000fc00u, 0x80000001u}, {0x7fe00000u, 0x0000fc00u, 0x80000000u}, {0x7fe00000u, 0x0000fbffu, 0xb8000000u}, {0x7fa00000u, 0x0000fc00u, 0xb8000000u}, {0x7fe00000u, 0x0000fbffu, 0x80000000u}}}},
    {{0x33800000u, 0x7fa00000u, 0xff800000u, 0x33800000u, 0x7f7fffffu, 0xabcdbc00u, 0x33800000u, 0x7fa00000u, 0xbf800000u}, {{{0x7fa00000u, 0x00007c00u, 0x7fa00000u}, {0x7fa00000u, 0x00007c00u, 0x7fa00000u}, {0x7fa00000u, 0x00007c00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00007c00u, 0x7fe00000u}, {0x7fa00000u, 0x00007bffu, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}}}},
    {{0xb8000000u, 0x7fa00000u, 0x80000000u, 0xb8000000u, 0x7f7fffffu, 0xabcdbc00u, 0xb8000000u, 0x7fa00000u, 0xbf800000u}, {{{0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x0000fbffu, 0x7fe00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}}}},
    {{0x33800000u, 0xff800000u, 0xff800000u, 0x33800000u, 0x7f800000u, 0xabcd0000u, 0x33800000u, 0xff800000u, 0x00000000u}, {{{0xff800000u, 0x00007c00u, 0xff800000u}, {0xff800000u, 0x00007c00u, 0xff800000u}, {0xff800000u, 0x00007c00u, 0xff800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xff800000u, 0x00007c00u, 0xff800000u}, {0xff800000u, 0x00007c00u, 0xff800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}}}},
    {{0x33800000u, 0x7f800000u, 0xffc02000u, 0x33800000u, 0x47800000u, 0xabcd8000u, 0x33800000u, 0x7f800000u, 0x80000000u}, {{{0xffc02000u, 0x00001c00u, 0x7f800000u}, {0xffc02000u, 0x00001c00u, 0x7f800000u}, {0xffc02000u, 0x00001c00u, 0x7f800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc02000u, 0x00001c00u, 0x7f800000u}, {0xffc02000u, 0x00001bffu, 0x7f800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}}}},
    {{0xb8000000u, 0x477ff000u, 0x00000000u, 0xb8000000u, 0x4f000000u, 0xabcd5800u, 0xb8000000u, 0x477ff000u, 0x43000000u}, {{{0xbffff000u, 0x0000fc00u, 0x42fc0040u}, {0xbffff000u, 0x0000fc00u, 0x42fc0040u}, {0xbffff000u, 0x0000fc00u, 0x42fc0040u}, {0x00000000u, 0x00008000u, 0x43000000u}, {0x00000000u, 0x00008000u, 0x43000000u}, {0xbffff000u, 0x0000fbffu, 0x42fc0040u}, {0xbffff000u, 0x0000fc00u, 0x42fc0040u}, {0x00000000u, 0x00008000u, 0x43000000u}}}},
    {{0x33800000u, 0x7fa00000u, 0x477fe000u, 0x33800000u, 0x47800000u, 0xabcd7d00u, 0x33800000u, 0x7fa00000u, 0x7fa00000u}, {{{0x7fa00000u, 0x00001c00u, 0x7fa00000u}, {0x7fa00000u, 0x00001c00u, 0x7fa00000u}, {0x7fa00000u, 0x00001c00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00001c00u, 0x7fe00000u}, {0x7fa00000u, 0x00001bffu, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}}}},
    {{0xb8000000u, 0x47800000u, 0x7fa00000u, 0xb8000000u, 0x7f7fffffu, 0xabcd7bffu, 0xb8000000u, 0x47800000u, 0x477fe000u}, {{{0x7fa00000u, 0x0000fc00u, 0x477fde00u}, {0x7fa00000u, 0x0000fc00u, 0x477fde00u}, {0x7fa00000u, 0x0000fc00u, 0x477fde00u}, {0x7fa00000u, 0x00008000u, 0x477fe000u}, {0x7fe00000u, 0x00008000u, 0x477fe000u}, {0x7fe00000u, 0x0000fbffu, 0x477fde00u}, {0x7fa00000u, 0x0000fc00u, 0x477fde00u}, {0x7fe00000u, 0x00008000u, 0x477fe000u}}}},
    {{0x33800000u, 0xff800000u, 0xbf800000u, 0x33800000u, 0x3f800000u, 0xabcd7bffu, 0x33800000u, 0xff800000u, 0x477fe000u}, {{{0xff800000u, 0x00000001u, 0xff800000u}, {0xff800000u, 0x00000001u, 0xff800000u}, {0xff800000u, 0x00000000u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}, {0xff800000u, 0x00000000u, 0xff800000u}, {0xff800000u, 0x00000000u, 0xff800000u}, {0xffc00000u, 0x00008000u, 0xffc00000u}}}},
    {{0xb8000000u, 0x477ff000u, 0x33800000u, 0xb8000000u, 0x3f800000u, 0xabcd8200u, 0xb8000000u, 0x477ff000u, 0xb8000000u}, {{{0xbffff000u, 0x00008200u, 0xbffff100u}, {0xbffff000u, 0x00008200u, 0xbffff100u}, {0xbffff000u, 0x00008000u, 0xbffff100u}, {0x00000000u, 0x00008000u, 0x80000000u}, {0x00000000u, 0x00008000u, 0x80000000u}, {0xbffff000u, 0x00008000u, 0xbffff100u}, {0xbffff000u, 0x00008000u, 0xbffff100u}, {0x00000000u, 0x00008000u, 0x80000000u}}}},
    {{0x33800000u, 0x7fa00000u, 0xb8000000u, 0x33800000u, 0xff800000u, 0xabcd7bffu, 0x33800000u, 0x7fa00000u, 0x477fe000u}, {{{0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fe00u, 0x7fa00000u}, {0x7fe00000u, 0x0000fe00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x0000fe00u, 0x7fe00000u}}}},
    {{0xff800000u, 0x00000001u, 0x43000000u, 0xff800000u, 0x47800000u, 0xabcd7d00u, 0xff800000u, 0x00000001u, 0x7fa00000u}, {{{0xff800000u, 0x0000fc00u, 0x7fa00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xff800000u, 0x0000fc00u, 0x7fa00000u}, {0xff800000u, 0x0000fc00u, 0x7fa00000u}, {0xff800000u, 0x0000fc00u, 0x7fe00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xff800000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0x7f800000u, 0x7fa00000u, 0x33800000u, 0x7f800000u, 0x80400000u, 0xabcd3c00u, 0x7f800000u, 0x7fa00000u, 0x3f800000u}, {{{0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fe00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}, {0x7fe00000u, 0x0000fe00u, 0x7fe00000u}, {0x7fa00000u, 0x0000fe00u, 0x7fa00000u}, {0x7fe00000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0x3f800000u, 0x00000001u, 0x7fa00000u, 0x3f800000u, 0xff800000u, 0xabcd0001u, 0x3f800000u, 0x00000001u, 0x33800000u}, {{{0x7fa00000u, 0x0000fc00u, 0x33800000u}, {0x7fa00000u, 0x0000fc00u, 0x33800000u}, {0x7fa00000u, 0x0000fc00u, 0x33800000u}, {0x7fa00000u, 0x0000fc00u, 0x00000001u}, {0x7fe00000u, 0x0000fc00u, 0x00000000u}, {0x7fe00000u, 0x0000fc00u, 0x33800000u}, {0x7fa00000u, 0x0000fc00u, 0x33800000u}, {0x7fe00000u, 0x0000fc00u, 0x00000000u}}}},
    {{0xb8000000u, 0x7fa00000u, 0x33800000u, 0xb8000000u, 0x4f000000u, 0xabcd7e00u, 0xb8000000u, 0x7fa00000u, 0x7fc00000u}, {{{0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x0000fbffu, 0x7fe00000u}, {0x7fa00000u, 0x0000fc00u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}}}},
    {{0xff800000u, 0x80400000u, 0x43000000u, 0xff800000u, 0x477ff000u, 0xabcd7d00u, 0xff800000u, 0x80400000u, 0x7fa00000u}, {{{0x7f800000u, 0x0000fc00u, 0x7fa00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7fa00000u}, {0x7f800000u, 0x0000fc00u, 0x7fa00000u}, {0x7f800000u, 0x0000fc00u, 0x7fe00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0xffc00000u, 0x0000fc00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7fe00000u}}}},
    {{0x33800000u, 0x4f000000u, 0x3f800000u, 0x33800000u, 0x47800000u, 0xabcdbc00u, 0x33800000u, 0x4f000000u, 0xbf800000u}, {{{0x43010000u, 0x00001c00u, 0x42fe0000u}, {0x43010000u, 0x00001c00u, 0x42fe0000u}, {0x43010000u, 0x00001c00u, 0x42fe0000u}, {0x3f800000u, 0x00008000u, 0xbf800000u}, {0x3f800000u, 0x00008000u, 0xbf800000u}, {0x43010000u, 0x00001c00u, 0x42fe0000u}, {0x43010000u, 0x00001bffu, 0x42fe0000u}, {0x3f800000u, 0x00008000u, 0xbf800000u}}}},
    {{0x7f800000u, 0x00000001u, 0x3f800000u, 0x7f800000u, 0x80400000u, 0xabcd5800u, 0x7f800000u, 0x00000001u, 0x43000000u}, {{{0x7f800000u, 0x0000fc00u, 0x7f800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0xffc00000u, 0x0000fe00u, 0xffc00000u}, {0x7f800000u, 0x0000fc00u, 0x7f800000u}}}},
    {{0x33800000u, 0x7fa00000u, 0x7fc00000u, 0x33800000u, 0x3f800000u, 0xabcd7d00u, 0x33800000u, 0x7fa00000u, 0x7fa00000u}, {{{0x7fa00000u, 0x00000001u, 0x7fa00000u}, {0x7fa00000u, 0x00000001u, 0x7fa00000u}, {0x7fa00000u, 0x00000000u, 0x7fa00000u}, {0x7fa00000u, 0x00008000u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}, {0x7fe00000u, 0x00000000u, 0x7fe00000u}, {0x7fa00000u, 0x00000000u, 0x7fa00000u}, {0x7fe00000u, 0x00008000u, 0x7fe00000u}}}},
}};

constexpr std::uint32_t Words = 12;
constexpr std::uint32_t Sentinel = 0xdeadbeefu;
constexpr std::uint32_t RandomRows = 2048;
constexpr std::uint32_t RandomModes = 32;
constexpr std::uint32_t RandomWords = 9 + RandomModes * 3;
alignas(256) std::array<std::uint32_t, RandomRows * RandomWords + 4> Data{};

RecompileResult Program(const std::string& body, std::uint32_t words, std::uint32_t group, std::span<const std::uint32_t> data) {
    MslProgram program;
    program.source = "#include <metal_stdlib>\nusing namespace metal;\n" + std::string(MslInterpolationText()) + R"(
kernel void main0(constant ulong* aps5_set0 [[buffer(0)]], uint lane [[thread_position_in_grid]])
{
    device uint* row = reinterpret_cast<device uint*>(aps5_set0[APS5_SLOT_0_0]) + lane * )" + std::to_string(words) + "u;\n" + body + "}\n";
    program.entryPoint = "main0";
    program.workgroup = {group, 1u, 1u};
    RecompileResult result{};
    result.msl = PackMslModuleWords(program);
    const auto base = reinterpret_cast<std::uintptr_t>(data.data());
    result.bindings.push_back({DescriptorKind::StorageBuffer, DescriptorRole::GuestBuffers, 0u, 0u, 1u,
        {static_cast<std::uint32_t>(base), static_cast<std::uint32_t>((base >> 32u) & 0xffffu), static_cast<std::uint32_t>(data.size_bytes()), 0x31016facu}, false});
    return result;
}

std::string Interpolated(const std::string& delta, const std::string& coordinate, const std::string& base, bool half, std::uint32_t mode) {
    return "aps5_interpolate(" + delta + ", " + coordinate + ", " + base + (half ? ", true, " : ", false, ") + std::to_string(mode) + "u)";
}

std::string RowValue(std::uint32_t word) {
    return "as_type<float>(row[" + std::to_string(word) + "])";
}

RecompileResult Compile(std::span<const std::uint32_t> modes, std::uint32_t words) {
    std::string body;
    for (std::uint32_t slot = 0; slot < modes.size(); ++slot) {
        for (std::uint32_t op = 0; op < 3u; ++op) {
            body += "    row[" + std::to_string(9u + slot * 3u + op) + "] = as_type<uint>(" + Interpolated(RowValue(op * 3u), RowValue(op * 3u + 1u), RowValue(op * 3u + 2u), op == 1u, modes[slot]) + ");\n";
        }
    }
    return Program(body, words, static_cast<std::uint32_t>(Rows.size()), Data);
}

std::uint32_t HalfBits(std::uint32_t bits) {
    const auto sign = (bits >> 16u) & 0x8000u;
    const auto magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u) return sign | 0x7c00u | ((magnitude >> 13u) & 0x3ffu);
    if (magnitude >= 0x47800000u) return sign | 0x7c00u;
    if (magnitude >= 0x38800000u) return sign | ((magnitude - 0x38000000u) >> 13u);
    return sign | static_cast<std::uint32_t>(std::bit_cast<float>(magnitude) * 0x1p24f);
}

void Run(AgcDriver::VulkanDevice& device, const std::array<Row, 32>& table, std::uint32_t flags, const char* name, std::uint32_t mode) {
    Data.fill(Sentinel);
    for (std::uint32_t row = 0; row < table.size(); ++row) std::copy(table[row].input.begin(), table[row].input.end(), Data.begin() + row * Words);
    const std::array<std::uint32_t, 1> modes{flags};
    device.Dispatch(Compile(modes, Words), 1u, 1u, 1u);
    device.WaitIdle();
    for (std::uint32_t row = 0; row < table.size(); ++row) {
        for (std::uint32_t input = 0; input < 9u; ++input) Require(Data[row * Words + input] == table[row].input[input], "interpolation modes changed an input");
        for (std::uint32_t op = 0; op < 3u; ++op) {
            const auto raw = Data[row * Words + 9u + op];
            const auto actual = op == 1u ? HalfBits(raw) : raw;
            const auto expected = table[row].expected[mode][op];
            char message[200];
            std::snprintf(message, sizeof(message), "%s, %s, row %u: got 0x%08x, expected 0x%08x", OpNames[op], name, row, actual, expected);
            Require(actual == expected, message);
        }
    }
    for (std::size_t index = table.size() * Words; index < Data.size(); ++index) Require(Data[index] == Sentinel, "interpolation modes wrote beyond the rows");
}

}

std::uint32_t Flush(std::uint32_t bits, bool flush, std::uint32_t smallestNormal) {
    const auto magnitude = bits & 0x7fffffffu;
    return flush && magnitude != 0u && magnitude < smallestNormal ? bits & 0x80000000u : bits;
}

bool NonFinite(std::uint32_t bits) { return (bits & 0x7f800000u) == 0x7f800000u; }
bool Nan(std::uint32_t bits) { return (bits & 0x7fffffffu) > 0x7f800000u; }
bool Infinite(std::uint32_t bits) { return (bits & 0x7fffffffu) == 0x7f800000u; }
bool Zero(std::uint32_t bits) { return (bits & 0x7fffffffu) == 0u; }

std::uint32_t Reference(std::uint32_t delta, std::uint32_t coordinate, std::uint32_t base, bool half, std::uint32_t mode) {
    const bool quiet = half || (mode & InterpolationQuiet) != 0u;
    const bool flush32 = (mode & InterpolationFlush32) != 0u;
    const bool flush16 = (mode & InterpolationFlush16) != 0u;
    const bool flushResult32 = (mode & InterpolationFlushResult32) != 0u;
    const bool flushResult16 = (mode & InterpolationFlushResult16) != 0u;
    const std::uint32_t rounding = half ? (mode >> InterpolationRound16Shift) & 3u : 0u;
    const auto d = Flush(delta, flush16, 0x38800000u);
    const auto c = Flush(coordinate, flush32, 0x00800000u);
    const auto b = half ? Flush(base, flush32, 0x00800000u) : Flush(base, flush16, 0x38800000u);
    const double fd = std::bit_cast<float>(d);
    const double fc = std::bit_cast<float>(c);
    const double fb = std::bit_cast<float>(b);
    std::uint32_t result = 0;
    if (NonFinite(d) || NonFinite(c) || NonFinite(b)) {
        const double unbounded = fd * fc + fb;
        result = std::isnan(unbounded) ? 0xffc00000u : (std::signbit(unbounded) ? 0xff800000u : 0x7f800000u);
        const auto quieted = [&](std::uint32_t bits) { return quiet ? bits | 0x00400000u : bits; };
        const bool invalid = (Infinite(d) && Zero(c)) || (Zero(d) && Infinite(c));
        if (Nan(b) && !invalid) result = quieted(b);
        if (Nan(c)) result = quieted(c);
        if (Nan(d)) result = quieted(d);
    } else {
        const double product = fd * fc;
        double sum = product + fb;
        const double back = sum - product;
        const double error = (product - (sum - back)) + (fb - back);
        if (error != 0.0 && (std::bit_cast<std::uint64_t>(sum) & 1u) == 0u) sum = std::nextafter(sum, error > 0.0 ? std::numeric_limits<double>::infinity() : -std::numeric_limits<double>::infinity());
        if (sum == 0.0 && rounding == 2u && !(product == 0.0 && !std::signbit(product) && fb == 0.0 && !std::signbit(fb))) sum = -0.0;
        double rounded = sum;
        if (sum != 0.0) {
            const int precision = half ? 11 : 24;
            const int smallest = half ? -24 : -149;
            const int step = std::max(std::ilogb(sum) - (precision - 1), smallest);
            const double scaled = std::ldexp(sum, -step);
            const double integral = rounding == 1u ? std::ceil(scaled) : rounding == 2u ? std::floor(scaled) : rounding == 3u ? std::trunc(scaled) : std::nearbyint(scaled);
            rounded = std::ldexp(integral, step);
        }
        if (half) {
            const double magnitude = std::fabs(rounded);
            const bool negative = std::signbit(rounded);
            if (rounding == 0u && magnitude > 65536.0) rounded = std::copysign(65536.0, rounded);
            if (rounding != 0u && magnitude > 65504.0) {
                const bool larger = (rounding == 1u && !negative) || (rounding == 2u && negative);
                rounded = std::copysign(larger ? 65536.0 : 65504.0, rounded);
            }
        }
        result = std::bit_cast<std::uint32_t>(static_cast<float>(rounded));
    }
    return half ? Flush(result, flushResult16, 0x38800000u) : Flush(result, flushResult32, 0x00800000u);
}

struct Generator {
    std::uint64_t state;
    std::uint64_t Next() {
        state += 0x9e3779b97f4a7c15ull;
        auto value = state;
        value = (value ^ (value >> 30u)) * 0xbf58476d1ce4e5b9ull;
        value = (value ^ (value >> 27u)) * 0x94d049bb133111ebull;
        return value ^ (value >> 31u);
    }
    std::uint32_t Pick(std::uint32_t count) { return static_cast<std::uint32_t>(Next() % count); }
    std::uint32_t Half() {
        constexpr std::array<std::uint32_t, 12> special{0x0000u, 0x8000u, 0x0001u, 0x8001u, 0x03ffu, 0x0400u, 0x3c00u, 0xbc00u, 0x7bffu, 0xfbffu, 0x7c00u, 0xfc00u};
        const auto bits = Pick(4u) == 0u ? special[Pick(static_cast<std::uint32_t>(special.size()))] : static_cast<std::uint32_t>(Next() & 0xffffu);
        const auto sign = (bits & 0x8000u) << 16u;
        const auto exponent = (bits >> 10u) & 0x1fu;
        const auto fraction = bits & 0x3ffu;
        if (exponent == 31u) return sign | 0x7f800000u | (fraction << 13u);
        if (exponent != 0u) return sign | ((exponent + 112u) << 23u) | (fraction << 13u);
        return sign | std::bit_cast<std::uint32_t>(static_cast<float>(fraction) * 0x1p-24f);
    }
    std::uint32_t Single() {
        constexpr std::array<std::uint32_t, 14> special{0x00000000u, 0x80000000u, 0x00000001u, 0x807fffffu, 0x00800000u, 0x3f800000u, 0xbf800000u, 0x7f7fffffu, 0xff7fffffu, 0x7f800000u, 0xff800000u, 0x7fc00000u, 0xffa00001u, 0x33800000u};
        switch (Pick(4u)) {
        case 0: return special[Pick(static_cast<std::uint32_t>(special.size()))];
        case 1: return static_cast<std::uint32_t>(Next());
        default: return (Pick(2u) << 31u) | ((Pick(254u) + 1u) << 23u) | static_cast<std::uint32_t>(Next() & 0x7fffffu);
        }
    }
    std::uint32_t Cancelling(std::uint32_t delta, std::uint32_t coordinate, bool half) {
        const double product = static_cast<double>(std::bit_cast<float>(delta)) * static_cast<double>(std::bit_cast<float>(coordinate));
        if (!std::isfinite(product)) return half ? Single() : Half();
        auto bits = std::bit_cast<std::uint32_t>(static_cast<float>(-product));
        if (Pick(2u) == 0u) bits += Pick(5u) - 2u;
        if (half) return bits;
        const auto value = std::bit_cast<float>(bits);
        if (!std::isfinite(value) || std::fabs(value) > 65504.0f) return Half();
        if (value == 0.0f) return bits;
        const auto exponent = std::max(std::ilogb(value) - 10, -24);
        return std::bit_cast<std::uint32_t>(static_cast<float>(std::ldexp(std::nearbyint(std::ldexp(value, -exponent)), exponent)));
    }
};

void RunRandom(AgcDriver::VulkanDevice& device) {
    std::array<std::uint32_t, RandomModes> modes{};
    for (std::uint32_t slot = 0; slot < RandomModes; ++slot) modes[slot] = DenormalFlags(slot >> 4u, (slot >> 2u) & 3u, slot & 3u) | (((slot + (slot >> 2u)) & 3u) << InterpolationRound16Shift);
    Generator generator{0x6b5f00000000ull};
    Data.fill(Sentinel);
    for (std::uint32_t row = 0; row < RandomRows; ++row) {
        for (std::uint32_t op = 0; op < 3u; ++op) {
            const bool half = op == 1u;
            const auto delta = generator.Half();
            const auto coordinate = generator.Single();
            const auto base = generator.Pick(3u) == 0u ? generator.Cancelling(delta, coordinate, half) : half ? generator.Single() : generator.Half();
            Data[row * RandomWords + op * 3u] = delta;
            Data[row * RandomWords + op * 3u + 1u] = coordinate;
            Data[row * RandomWords + op * 3u + 2u] = base;
        }
    }
    device.Dispatch(Compile(modes, RandomWords), RandomRows / static_cast<std::uint32_t>(Rows.size()), 1u, 1u);
    device.WaitIdle();
    for (std::uint32_t row = 0; row < RandomRows; ++row) {
        for (std::uint32_t slot = 0; slot < RandomModes; ++slot) {
            for (std::uint32_t op = 0; op < 3u; ++op) {
                const auto* input = &Data[row * RandomWords + op * 3u];
                const auto expected = Reference(input[0], input[1], input[2], op == 1u, modes[slot]);
                const auto actual = Data[row * RandomWords + 9u + slot * 3u + op];
                char message[240];
                std::snprintf(message, sizeof(message), "%s, mode 0x%x, random row %u: 0x%08x * 0x%08x + 0x%08x gave 0x%08x, reference 0x%08x",
                    OpNames[op], modes[slot], row, input[0], input[1], input[2], actual, expected);
                Require(actual == expected, message);
            }
        }
    }
    for (std::size_t index = RandomRows * RandomWords; index < Data.size(); ++index) Require(Data[index] == Sentinel, "random interpolation rows wrote beyond the rows");
}

constexpr std::uint32_t ChainWords = 8;
constexpr std::uint32_t ChainGroup = 64;
alignas(256) std::array<std::uint32_t, (1u << 16u) * ChainWords> ChainData{};

RecompileResult CompileChain(std::span<const std::uint32_t> steps, bool half) {
    std::string body = "    float value = " + RowValue(5u) + ";\n";
    for (std::uint32_t step = 0; step < steps.size(); ++step) body += "    value = " + Interpolated(RowValue(step % 4u), RowValue(4u), "value", half, steps[step]) + ";\n";
    return Program(body + "    row[6] = as_type<uint>(value);\n", ChainWords, ChainGroup, ChainData);
}

void FillChains(std::uint32_t lanes, bool half, bool special) {
    Generator generator{half ? 0x6b5f00000001ull : 0x6b5f00000002ull};
    const auto mantissa = [&]() {
        const auto bits = generator.Pick(3u) == 0u ? 1u + generator.Pick(23u) : 23u;
        return static_cast<std::uint32_t>(generator.Next() & 0x7fffffu) & ~((1u << (23u - bits)) - 1u);
    };
    const auto value = [&](std::uint32_t lowest, std::uint32_t count) { return (generator.Pick(2u) << 31u) | ((lowest + generator.Pick(count)) << 23u) | mantissa(); };
    ChainData.fill(Sentinel);
    for (std::uint32_t lane = 0; lane < lanes; ++lane) {
        auto* row = &ChainData[lane * ChainWords];
        for (std::uint32_t index = 0; index < 4u; ++index) row[index] = special && generator.Pick(8u) == 0u ? generator.Half() : special && generator.Pick(8u) == 0u ? generator.Single() : value(112u, 16u);
        row[4] = special && generator.Pick(8u) == 0u ? generator.Single() : value(117u, 10u) & 0x7fffffffu;
        row[5] = special && generator.Pick(8u) == 0u ? generator.Single() : value(110u, 24u);
    }
}

std::uint32_t ChainReference(const std::uint32_t* row, std::span<const std::uint32_t> steps, bool half) {
    auto value = row[5];
    for (std::uint32_t step = 0; step < steps.size(); ++step) value = Reference(row[step % 4u], row[4], value, half, steps[step]);
    return value;
}

void RunChains(AgcDriver::VulkanDevice& device) {
    constexpr std::uint32_t lanes = 8192;
    std::array<std::uint32_t, 2 * RandomModes> steps{};
    for (std::uint32_t step = 0; step < steps.size(); ++step) steps[step] = DenormalFlags((step >> 4u) & 1u, (step >> 2u) & 3u, step & 3u) | (((step + (step >> 3u)) & 3u) << InterpolationRound16Shift);
    for (const bool half : {false, true}) {
        FillChains(lanes, half, true);
        device.Dispatch(CompileChain(steps, half), lanes / ChainGroup, 1u, 1u);
        device.WaitIdle();
        for (std::uint32_t lane = 0; lane < lanes; ++lane) {
            const auto* row = &ChainData[lane * ChainWords];
            const auto expected = ChainReference(row, steps, half);
            char message[200];
            std::snprintf(message, sizeof(message), "%s chain, lane %u: 0x%08x 0x%08x 0x%08x 0x%08x * 0x%08x from 0x%08x gave 0x%08x, reference 0x%08x",
                half ? "f16" : "f32", lane, row[0], row[1], row[2], row[3], row[4], row[5], row[6], expected);
            Require(row[6] == expected, message);
        }
    }
}

int main() {
    try {
        const auto device = OpenVulkanTestDevice();
        if (!device) return VulkanTestSkipped;
        for (std::uint32_t mode = 0; mode < ModeFlags.size(); ++mode) {
            Run(*device, Rows, ModeFlags[mode], ModeNames[mode], mode);
            Run(*device, SplitRows, SplitModeFlags[mode], SplitModeNames[mode], mode);
        }
        RunRandom(*device);
        RunChains(*device);
        std::puts("interpolation modes passed: 32 hardware rows in 8 float modes, 32 in 8 split denormal and f16 rounding modes, 2048 random rows against the reference in 32 float modes, 3 ops, 8192 chains of 64 f32 and f16 interpolations");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
