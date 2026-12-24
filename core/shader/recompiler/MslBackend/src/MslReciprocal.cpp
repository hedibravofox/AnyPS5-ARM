#include "MslBackend/MslReciprocal.hpp"
#include "ReciprocalTables.hpp"

#include <cstddef>
#include <string_view>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view Functions = R"MSL(static uint aps5_rcp_start(uint index)
{
    const uint clamped = min(index, uint(sizeof(aps5_rcp_starts) / 2u) - 1u);
    return (aps5_rcp_starts[clamped >> 1u] >> ((clamped & 1u) << 4u)) & 0xffffu;
}

static uint aps5_rcp_entry(uint index)
{
    const uint clamped = min(index, uint(sizeof(aps5_rcp_corrections) / 2u) - 1u);
    return (aps5_rcp_corrections[clamped >> 1u] >> ((clamped & 1u) << 4u)) & 0xffffu;
}

static uint aps5_rcp_correction(uint mantissa)
{
    const uint bucket = mantissa >> 12u;
    const uint key = mantissa & 0xfffu;
    const uint end = aps5_rcp_start(bucket + 1u);
    uint first = aps5_rcp_start(bucket);
    uint remaining = end - first;
    for (uint step = 8u; step != 0u; step >>= 1u)
    {
        if (step <= remaining && (aps5_rcp_entry(first + step - 1u) & 0xfffu) < key)
        {
            first += step;
            remaining -= step;
        }
    }
    const uint entry = aps5_rcp_entry(first);
    if (first >= end || (entry & 0xfffu) != key) return 0u;
    return (entry & 0x1000u) != 0u ? 1u : 0xffffffffu;
}

static float aps5_rcp(float value)
{
    const uint bits = as_type<uint>(value);
    const uint exponent = (bits >> 23u) & 0xffu;
    const uint mantissa = bits & 0x7fffffu;
    const uint segment = mantissa >> 18u;
    const uint fraction = mantissa & 0x3ffffu;
    const uint higher = aps5_rcp_higher[segment];
    const ulong product = ulong(aps5_rcp_linear[segment]) * ulong(fraction);
    const bool wide = uint(product >> 32u) >= 64u;
    const uint quotient = uint(product >> (wide ? 15u : 14u));
    const uint midpoint = wide ? 0x4000u : 0x2000u;
    const uint remainder = uint(product) & (wide ? 0x7fffu : 0x3fffu);
    const bool up = remainder > midpoint || (remainder == midpoint && (quotient & 1u) != 0u);
    const uint linear = (quotient + (up ? 1u : 0u)) << (wide ? 1u : 0u);
    const uint middle = fraction >> 1u;
    const uint cubic = (higher >> 16u) * fraction;
    const ulong inner = ((ulong(higher & 0xffffu) * ulong(middle)) << 18u) - ulong(cubic) * ulong(middle);
    const ulong upper = ulong(uint(inner >> 32u)) * ulong(middle);
    const ulong lower = ulong(uint(inner)) * ulong(middle);
    const uint quadratic = uint(upper >> 17u) + (((uint(upper) & 0x1ffffu) + uint(lower >> 32u)) >> 17u);
    const uint sum = (aps5_rcp_constant[segment] << 4u) - linear + (quadratic << 1u) + 32u;
    const uint dropped = sum & 63u;
    const uint correction = dropped < 2u || dropped >= 62u ? aps5_rcp_correction(mantissa) : 0u;
    const uint normalized = (sum >> 6u) + 0x3e800000u + correction;
    const uint result = (normalized >> 23u) + 127u - exponent;
    const uint exact = (bits & 0x80000000u) | (result << 23u) | (normalized & 0x7fffffu);
    const bool normal = exponent != 0u && exponent != 0xffu && int(result) > 0 && int(result) < 0xff;
    return normal ? as_type<float>(exact) : 1.0f / value;
}

)MSL";

template <std::size_t Size>
std::string Table(std::string_view name, const std::array<std::uint32_t, Size>& values) {
    std::string text = "constant uint " + std::string(name) + "[" + std::to_string(Size) + "] = {";
    for (std::size_t index = 0; index < Size; ++index) text += (index % 8u == 0u ? "\n    " : " ") + std::to_string(values[index]) + "u,";
    return text + "\n};\n\n";
}

}

std::string MslReciprocalPrelude() {
    return "\n" + Table("aps5_rcp_constant", ReciprocalConstant) + Table("aps5_rcp_linear", ReciprocalLinear) + Table("aps5_rcp_higher", ReciprocalHigherOrder) + Table("aps5_rcp_starts", ReciprocalCorrectionStarts) + Table("aps5_rcp_corrections", ReciprocalCorrections) + std::string(Functions);
}

}
