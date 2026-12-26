#include "MslBackend/MslEmitter.hpp"
#include "MslBackend/MslMesh.hpp"
#include "MslBackend/MslDataCounters.hpp"
#include "MslBackend/MslFloat64.hpp"
#include "MslBackend/MslImageAtomics.hpp"
#include "MslBackend/MslReciprocal.hpp"
#include "MslBackend/MslTargetMerge.hpp"
#include "MslBackend/MslWordAtomics.hpp"
#include "MslBackend/MslAtomics64.hpp"
#include "MslTessellation.hpp"
#include "IntermediateRepresentation/IrBlock.hpp"
#include "IntermediateRepresentation/IrOpcode.hpp"
#include "IntermediateRepresentation/IrValue.hpp"
#include "RdnaDecoder/RdnaDescriptorFormat.hpp"
#include "RdnaDecoder/RdnaInstructionDecoder.hpp"
#include "RuntimeAbi.hpp"
#include "BdaAbi.hpp"
#include "DeviceFeature.hpp"
#include "ImageTableAbi.hpp"
#include "SplitStateAbi.hpp"
#include "PipelineSpecialization.hpp"
#include "EmitterSupport/BarrierFlow.hpp"
#include "EmitterSupport/AlphaCoverage.hpp"
#include "EmitterSupport/LaneReductions.hpp"
#include "EmitterSupport/ProgramRequirements.hpp"
#include "EmitterSupport/ImageDimensions.hpp"
#include "EmitterSupport/BufferFormatInfo.hpp"
#include "EmitterSupport/SrgbToLinear.hpp"
#include <cmath>
#include "Optimization/ResourceMaterializer.hpp"
#include "RdnaDecoder/RdnaImageOpDecoder.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <atomic>
#include <bit>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ShaderRecompiler {

enum class BarrierUse : std::uint8_t { None, Rounds, WaveLds, Guest, Votes };

static void NoteBarrierFlow(BarrierUse use, std::uint64_t program, bool severalSubgroups, const std::string& reason);

namespace {

constexpr std::string_view Prelude = R"(#include <metal_stdlib>
using namespace metal;
#if __METAL_VERSION__ >= 320
#define APS5_COHERENT coherent
#else
#define APS5_COHERENT volatile
#endif
#pragma clang diagnostic ignored "-Wunused-variable"

static inline uint aps5_f16_rte(float value)
{
    const uint bits = as_type<uint>(value);
    const uint magnitude = bits & 0x7fffffffu;
    const uint nearest = uint(as_type<ushort>(half(value))) & 0x7fffu;
    return ((bits >> 16u) & 0x8000u) | (magnitude > 0x7f800000u ? (0x7e00u | ((magnitude & 0x7fffffu) >> 13u)) : nearest);
}

static inline uint aps5_f16_rtz(float value)
{
    const uint nearest = aps5_f16_rte(value);
    return abs(float(as_type<half2>(nearest).x)) > abs(value) ? nearest - 1u : nearest;
}

static inline uint aps5_float_flush(uint value, bool enabled)
{
    return enabled && (value & 0x7fffffffu) < 0x00800000u ? (value & 0x80000000u) : value;
}

static inline bool aps5_float_nan(uint value)
{
    return (value & 0x7fffffffu) > 0x7f800000u;
}

static inline bool aps5_float_equal(uint left, uint right)
{
    return (left == right && !aps5_float_nan(left)) || ((left | right) & 0x7fffffffu) == 0u;
}

static inline uint aps5_fadd_result(uint old, uint data, uint sum)
{
    uint result = aps5_float_nan(sum) ? 0xffc00000u : sum;
    result = aps5_float_nan(old) ? (old | 0x00400000u) : result;
    return aps5_float_nan(data) ? (data | 0x00400000u) : result;
}

static inline uint aps5_float_order(uint value)
{
    return (value & 0x80000000u) != 0u ? ~value : (value | 0x80000000u);
}

static inline uint aps5_fminmax(uint old, uint source, bool maxValue, bool flush)
{
    old = aps5_float_flush(old, flush);
    source = aps5_float_flush(source, flush);
    const bool better = maxValue ? aps5_float_order(source) > aps5_float_order(old) : aps5_float_order(source) < aps5_float_order(old);
    uint result = better ? source : old;
    result = aps5_float_nan(old) ? source : result;
    result = aps5_float_nan(source) ? old : result;
    result = aps5_float_nan(source) && aps5_float_nan(old) ? source : result;
    result = aps5_float_nan(old) && (old & 0x00400000u) == 0u ? (old | 0x00400000u) : result;
    return aps5_float_nan(source) && (source & 0x00400000u) == 0u ? (source | 0x00400000u) : result;
}

static inline uint aps5_lds_fminmax(threadgroup uint* word, uint source, bool maxValue, bool flush)
{
    threadgroup atomic_uint* target = reinterpret_cast<threadgroup atomic_uint*>(word);
    uint observed = atomic_load_explicit(target, memory_order_relaxed);
    while (true) {
        uint expected = observed;
        if (atomic_compare_exchange_weak_explicit(target, &expected, aps5_fminmax(observed, source, maxValue, flush), memory_order_relaxed, memory_order_relaxed)) return observed;
        observed = expected;
    }
}

static inline uint aps5_device_fminmax(device uint* word, uint source, bool maxValue, bool flush)
{
    device atomic_uint* target = reinterpret_cast<device atomic_uint*>(word);
    uint observed = atomic_load_explicit(target, memory_order_relaxed);
    while (true) {
        uint expected = observed;
        if (atomic_compare_exchange_weak_explicit(target, &expected, aps5_fminmax(observed, source, maxValue, flush), memory_order_relaxed, memory_order_relaxed)) return observed;
        observed = expected;
    }
}

static inline uint aps5_atomic_inc(device atomic_uint* target, uint limit)
{
    uint observed = atomic_load_explicit(target, memory_order_relaxed);
    while (true) {
        uint expected = observed;
        if (atomic_compare_exchange_weak_explicit(target, &expected, observed >= limit ? 0u : observed + 1u, memory_order_relaxed, memory_order_relaxed)) return observed;
        observed = expected;
    }
}

static inline uint aps5_atomic_dec(device atomic_uint* target, uint limit)
{
    uint observed = atomic_load_explicit(target, memory_order_relaxed);
    while (true) {
        uint expected = observed;
        if (atomic_compare_exchange_weak_explicit(target, &expected, (observed == 0u || observed > limit) ? limit : observed - 1u, memory_order_relaxed, memory_order_relaxed)) return observed;
        observed = expected;
    }
}

static inline uint aps5_atomic_inc(threadgroup atomic_uint* target, uint limit)
{
    uint observed = atomic_load_explicit(target, memory_order_relaxed);
    while (true) {
        uint expected = observed;
        if (atomic_compare_exchange_weak_explicit(target, &expected, observed >= limit ? 0u : observed + 1u, memory_order_relaxed, memory_order_relaxed)) return observed;
        observed = expected;
    }
}

static inline uint aps5_atomic_dec(threadgroup atomic_uint* target, uint limit)
{
    uint observed = atomic_load_explicit(target, memory_order_relaxed);
    while (true) {
        uint expected = observed;
        if (atomic_compare_exchange_weak_explicit(target, &expected, (observed == 0u || observed > limit) ? limit : observed - 1u, memory_order_relaxed, memory_order_relaxed)) return observed;
        observed = expected;
    }
}

static inline bool aps5_class(float value, uint mask)
{
    const uint bits = as_type<uint>(value);
    const bool sign = (bits & 0x80000000u) != 0u;
    const uint magnitude = bits & 0x7fffffffu;
    const uint exponent = magnitude & 0x7f800000u;
    const uint mantissa = magnitude & 0x007fffffu;
    const bool quiet = (mantissa & 0x00400000u) != 0u;
    const bool infExponent = exponent == 0x7f800000u;
    const bool nan = infExponent && mantissa != 0u;
    const bool inf = infExponent && mantissa == 0u;
    const bool normal = exponent != 0u && !infExponent;
    const bool denorm = exponent == 0u && mantissa != 0u;
    const bool zero = magnitude == 0u;
    const bool classes[10] = {nan && !quiet, nan && quiet, inf && sign, normal && sign, denorm && sign, zero && sign, zero && !sign, denorm && !sign, normal && !sign, inf && !sign};
    bool match = false;
    for (uint bit = 0u; bit < 10u; ++bit) match = match || (((mask >> bit) & 1u) != 0u && classes[bit]);
    return match;
}

static inline uint aps5_f16_rte_narrow(float value)
{
    return ((as_type<uint>(value) >> 16u) & 0x8000u) | (uint(as_type<ushort>(half(value))) & 0x7fffu);
}

static inline uint aps5_f16_rtz_narrow(float value)
{
    const uint magnitude = as_type<uint>(value) & 0x7fffffffu;
    return magnitude > 0x7f800000u ? aps5_f16_rte_narrow(value) : aps5_f16_rtz(value);
}

static inline uint aps5_d16_float(float value, bool towardZero)
{
    const uint rounded = (towardZero ? aps5_f16_rtz(value) : aps5_f16_rte(value)) & 0xffffu;
    if (!isnan(value)) return rounded;
    const uint bits = as_type<uint>(value);
    const uint mantissa = (bits >> 13u) & 0x3ffu;
    return ((bits >> 16u) & 0x8000u) | 0x7c00u | (mantissa == 0u ? 1u : mantissa);
}

static inline uint aps5_f16_exact(uint bits16)
{
    const uint sign = (bits16 & 0x8000u) << 16u;
    const uint exponent = (bits16 >> 10u) & 0x1fu;
    const uint mantissa = bits16 & 0x3ffu;
    const uint normal = ((exponent + 112u) << 23u) | (mantissa << 13u);
    const uint special = 0x7f800000u | (mantissa << 13u);
    const uint msb = 31u - clz(mantissa == 0u ? 1u : mantissa);
    const uint subnormal = mantissa == 0u ? 0u : (((msb + 103u) << 23u) | ((mantissa << (23u - msb)) & 0x7fffffu));
    return sign | (exponent == 31u ? special : (exponent == 0u ? subnormal : normal));
}

static inline float aps5_f16_decoded(uint bits)
{
    const uint sign = (bits & 0x8000u) << 16u;
    const uint exponent = (bits >> 10u) & 0x1fu;
    const uint mantissa = bits & 0x3ffu;
    const uint normal = ((exponent + 112u) << 23u) | (mantissa << 13u);
    const uint special = 0x7f800000u | (mantissa << 13u);
    const uint subnormal = as_type<uint>(float(mantissa) * 0x1p-24f);
    const uint finite = exponent == 0u ? subnormal : normal;
    return as_type<float>(sign | (exponent == 0x1fu ? special : finite));
}

static inline uint aps5_med3_pick(uint l, uint r, bool maxValue)
{
    const uint either = l | r;
    const bool bothZero = (either & 0x7fffffffu) == 0u;
    const uint zeroBits = maxValue ? (l & r) : either;
    const bool first = maxValue ? (as_type<float>(l) >= as_type<float>(r)) : (as_type<float>(l) < as_type<float>(r));
    return bothZero ? zeroBits : (first ? l : r);
}

static inline float aps5_med3(float x, float y, float z)
{
    const uint a = as_type<uint>(x);
    const uint b = as_type<uint>(y);
    const uint c = as_type<uint>(z);
    const bool nanA = (a & 0x7fffffffu) > 0x7f800000u;
    const bool nanB = (b & 0x7fffffffu) > 0x7f800000u;
    const bool nanC = (c & 0x7fffffffu) > 0x7f800000u;
    const uint minAb = nanB ? a : aps5_med3_pick(a, b, false);
    const uint min3 = nanC ? minAb : aps5_med3_pick(minAb, c, false);
    const uint median = aps5_med3_pick(minAb, aps5_med3_pick(aps5_med3_pick(a, b, true), c, false), true);
    return as_type<float>((nanA || nanB || nanC) ? min3 : median);
}

template<typename T>
T spvFAdd(T l, T r)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(T(1), l, r);
}

template<typename T>
T spvFSub(T l, T r)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(T(-1), r, l);
}

template<typename T>
T spvFMul(T l, T r)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(l, r, T(-0.0));
}

static inline float aps5_fma(float a, float b, float c)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(a, b, c);
}

static inline bool aps5_nan_bits(uint bits)
{
    return (bits & 0x7fffffffu) > 0x7f800000u;
}

static inline bool aps5_ordered(float l, float r)
{
    return (as_type<uint>(l) & 0x7fffffffu) <= 0x7f800000u && (as_type<uint>(r) & 0x7fffffffu) <= 0x7f800000u;
}

static inline float aps5_fminmax(float l, float r, bool maximum)
{
    const uint lb = as_type<uint>(l);
    const uint rb = as_type<uint>(r);
    const bool numeric = maximum ? l >= r : l < r;
    const uint ordered = numeric ? lb : rb;
    const bool bothZero = (lb & 0x7fffffffu) == 0u && (rb & 0x7fffffffu) == 0u;
    const uint zeroBits = maximum ? (lb & rb) : (lb | rb);
    const uint numericBits = bothZero ? zeroBits : ordered;
    return as_type<float>(aps5_nan_bits(rb) ? lb : numericBits);
}

static inline uint aps5_find_umsb(uint value)
{
    return value == 0u ? 0xffffffffu : 31u - clz(value);
}

static inline uint aps5_find_ilsb(uint value)
{
    return value == 0u ? 0xffffffffu : ctz(value);
}

struct aps5_descriptor
{
    uint records;
    uint stride;
    uint word3;
    bool swizzle;
    uint index;
    bool valid;
};

static inline aps5_descriptor aps5_buffer_descriptor(uint w0, uint baseHigh, uint w2, uint word1, uint word3, uint index)
{
    aps5_descriptor d;
    d.records = w2;
    d.stride = extract_bits(word1, 16u, 14u);
    d.word3 = word3;
    d.swizzle = d.stride != 0u && extract_bits(word1, 31u, 1u) != 0u;
    d.index = index;
    d.valid = w2 != 0u && (w0 != 0u || extract_bits(baseHigh, 0u, 16u) != 0u);
    return d;
}

static inline uint2 aps5_byte_address(aps5_descriptor d, uint offset, uint soffset, uint bytes)
{
    const uint indexShift = extract_bits(d.word3, 21u, 2u) + 3u;
    const uint indices = 1u << indexShift;
    const uint indexMsb = d.index >> indexShift;
    const uint indexLsb = d.index & (indices - 1u);
    const uint swizzled = (indexMsb * d.stride + (offset & ~3u)) * indices + ((indexLsb << 2u) + (offset & 3u));
    const uint linear = d.index * d.stride + offset;
    const uint byteAddress = (d.swizzle ? swizzled : linear) + soffset;
    const uint mode = extract_bits(d.word3, 28u, 2u);
    const bool indexInBounds = d.index < d.records;
    const bool structured = indexInBounds && offset < d.stride;
    const uint rawRecords = d.records - soffset;
    const bool fitsStride = d.stride >= bytes && offset <= d.stride - bytes;
    const bool fitsRaw = rawRecords >= bytes && offset <= rawRecords - bytes;
    const bool raw = soffset <= d.records && (d.swizzle ? (d.index < rawRecords && fitsStride) : fitsRaw);
    bool inBounds = mode == 0u ? structured : indexInBounds;
    inBounds = mode < 2u ? inBounds : (mode == 2u ? d.records != 0u : raw);
    inBounds = d.valid && extract_bits(d.word3, 12u, 7u) != 0u && inBounds;
    return uint2(byteAddress, inBounds ? 1u : 0u);
}

struct aps5_buffer
{
    device uint* data;
    uint length;
    uint byteOffset;
    uint misalignment;
    uint access;
};

static inline uint aps5_load_word(aps5_buffer b, uint index)
{
    if (b.access == 2u) return atomic_load_explicit(reinterpret_cast<device atomic_uint*>(b.data + index), memory_order_relaxed);
    if (b.access == 1u) {
        APS5_COHERENT device uint* coherentData = b.data;
        return coherentData[index];
    }
    return b.data[index];
}

static inline uint aps5_read_dword(aps5_buffer b, uint address, bool enable)
{
    const uint index = (address >> 2u) + (b.byteOffset >> 2u);
    const bool unaligned = b.misalignment != 0u;
    const uint next = index + 1u;
    const uint last = unaligned ? next : index;
    if (!(enable && last < b.length)) return 0u;
    const uint shift = b.misalignment << 3u;
    const uint low = aps5_load_word(b, index) >> shift;
    const uint high = unaligned ? aps5_load_word(b, next) << (32u - shift) : 0u;
    return low | high;
}

static inline __attribute__((always_inline)) uint aps5_read_const(aps5_buffer b, uint strideWord, uint records, uint baseLow, uint baseHigh, uint start, uint offset, bool whole)
{
    const uint stride = extract_bits(strideWord, 16u, 14u);
    const bool valid = records != 0u && (baseLow != 0u || (baseHigh & 0xffffu) != 0u);
    const ulong size = stride == 0u ? ulong(records) : ulong(stride) * ulong(records);
    const uint limit = uint(min(size, 0x100000000ul) >> 2u);
    const uint address = start + offset;
    const bool carry = address >= start;
    const uint byte = address & 0xfffffffcu;
    const bool bounded = carry && valid && (byte >> 2u) < limit;
    return aps5_read_dword(b, byte, whole ? carry : bounded);
}

static inline uint aps5_read_bits(aps5_buffer b, uint address, bool enable, uint bits)
{
    return (aps5_read_dword(b, address, enable) >> ((address & 3u) << 3u)) & ((1u << bits) - 1u);
}

static inline uint aps5_read_half(aps5_buffer b, uint address, bool enable)
{
    const uint low = aps5_read_bits(b, address, enable, 16u);
    if ((address & 3u) != 3u) return low;
    return (low & 0xffu) | (aps5_read_bits(b, address + 1u, enable, 8u) << 8u);
}

static inline void aps5_update(device uint* word, uint mask, uint replacement)
{
    device atomic_uint* target = reinterpret_cast<device atomic_uint*>(word);
    uint old = atomic_load_explicit(target, memory_order_relaxed);
    while (!atomic_compare_exchange_weak_explicit(target, &old, (old & ~mask) | replacement, memory_order_relaxed, memory_order_relaxed)) {
    }
}

static inline void aps5_write_dword(aps5_buffer b, uint address, uint value)
{
    const uint index = (address >> 2u) + (b.byteOffset >> 2u);
    const bool unaligned = b.misalignment != 0u;
    const uint next = index + 1u;
    const uint last = unaligned ? next : index;
    if (!(last < b.length)) return;
    if (!unaligned) {
        if (b.access == 2u) {
            atomic_store_explicit(reinterpret_cast<device atomic_uint*>(b.data + index), value, memory_order_relaxed);
        } else if (b.access == 1u) {
            APS5_COHERENT device uint* coherentData = b.data;
            coherentData[index] = value;
        } else {
            b.data[index] = value;
        }
        return;
    }
    const uint shift = b.misalignment << 3u;
    const uint remaining = 32u - shift;
    aps5_update(b.data + index, 0xffffffffu << shift, value << shift);
    aps5_update(b.data + next, 0xffffffffu >> remaining, value >> remaining);
}

static inline void aps5_write_bits(aps5_buffer b, uint address, uint value, uint bits, bool byteStores)
{
    const uint index = (address >> 2u) + (b.byteOffset >> 2u);
    if (byteStores) {
        const uint last = b.misalignment != 0u ? index + 1u : index;
        if (!(last < b.length)) return;
        const uint first = (index << 2u) + b.misalignment + (address & 3u);
        for (uint byte = 0u; byte < bits / 8u; ++byte) {
            const uchar stored = uchar(value >> (byte * 8u));
            if (b.access != 0u) {
                APS5_COHERENT device uchar* bytes = reinterpret_cast<APS5_COHERENT device uchar*>(b.data);
                bytes[first + byte] = stored;
            } else {
                reinterpret_cast<device uchar*>(b.data)[first + byte] = stored;
            }
        }
        return;
    }
    const uint position = b.misalignment + (address & 3u);
    const uint firstWord = index + (position >> 2u);
    const uint lastWord = index + ((position + (bits + 7u) / 8u - 1u) >> 2u);
    if (!(lastWord < b.length)) return;
    const uint mask = (1u << bits) - 1u;
    const uint masked = value & mask;
    const uint shift = (position & 3u) << 3u;
    aps5_update(b.data + firstWord, mask << shift, masked << shift);
    if (firstWord != lastWord) {
        const uint remaining = 32u - shift;
        aps5_update(b.data + lastWord, mask >> remaining, masked >> remaining);
    }
}

)";

constexpr std::string_view SimdLanePrelude = R"(
uint4 aps5_ballot(bool predicate)
{
    const ulong bits = static_cast<ulong>(static_cast<simd_vote::vote_t>(simd_ballot(predicate)));
    return uint4(uint(bits), uint(bits >> 32u), 0u, 0u);
}

bool aps5_ballot_bit(uint4 ballot, uint lane)
{
    return ((((lane & 32u) != 0u) ? ballot.y : ballot.x) >> (lane & 31u) & 1u) != 0u;
}

uint aps5_first_lane(uint4 ballot)
{
    return ballot.x != 0u ? ctz(ballot.x) : (ballot.y != 0u ? 32u + ctz(ballot.y) : 0u);
}

uint aps5_masked_read(uint source, uint lane, bool exec)
{
    const uint value = simd_shuffle(source, ushort(lane));
    const uint active = simd_shuffle(exec ? 1u : 0u, ushort(lane));
    const uint4 present = aps5_ballot(true);
    return (active != 0u && aps5_ballot_bit(present, lane)) ? value : 0u;
}

uint aps5_permute(uint source, uint address, bool exec, uint lane)
{
    const uint base = lane & ~31u;
    const uint own = lane & 31u;
    const uint active = exec ? 1u : 0u;
    uint result = 0u;
    for (uint from = 0u; from < 32u; ++from) {
        const ushort index = ushort(base | from);
        const uint value = simd_shuffle(source, index);
        const uint target = simd_shuffle(address, index);
        const uint enabled = simd_shuffle(active, index);
        if (enabled != 0u && ((target >> 2u) & 31u) == own) result = value;
    }
    return result;
}
)";

constexpr std::string_view OneLanePrelude = R"(
uint4 aps5_ballot(bool predicate)
{
    return uint4(predicate ? 1u : 0u, 0u, 0u, 0u);
}

bool aps5_ballot_bit(uint4 ballot, uint lane)
{
    return ((((lane & 32u) != 0u) ? ballot.y : ballot.x) >> (lane & 31u) & 1u) != 0u;
}

uint aps5_first_lane(uint4 ballot)
{
    return ballot.x != 0u ? ctz(ballot.x) : (ballot.y != 0u ? 32u + ctz(ballot.y) : 0u);
}

uint aps5_masked_read(uint source, uint lane, bool exec)
{
    return (exec && aps5_ballot_bit(aps5_ballot(true), lane)) ? source : 0u;
}

uint aps5_permute(uint source, uint address, bool exec, uint lane)
{
    return (exec && ((address >> 2u) & 31u) == (lane & 31u)) ? source : 0u;
}
)";

using LaneReductions::DppFirstLaneSource;
using LaneReductions::DsSwizzleFirstLaneSource;

std::string Hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%xu", static_cast<unsigned>(value));
    return text;
}

std::string Decimal(std::uint32_t value) {
    return std::to_string(value);
}

std::string FoldedField(const std::string& word, std::uint32_t shift, std::uint32_t bits) {
    return "((" + word + " >> " + Decimal(shift) + "u) & " + Hex((1u << bits) - 1u) + ")";
}

std::string Spec(std::uint32_t id) {
    return "APS5_SPEC_" + Decimal(id);
}

std::string TablePrelude() {
    namespace Abi = ImageTableAbi;
    const auto field = [](std::uint32_t index) { return "m[header + " + Hex(index) + "]"; };
    const auto outside = Hex(Abi::PoisonCode(Abi::OutsideSnapshotPoison));
    std::string text;
    text += "struct aps5_table_word\n{\n    uint code;\n    uint lo;\n    uint hi;\n};\n\n";
    text += "static inline bool aps5_table_poisoned(uint code)\n{\n    return (code & " + Hex(Abi::PoisonFlag) + ") != 0u;\n}\n\n";
    text += "static inline aps5_table_word aps5_table_column(device const uint* m, uint header, uint offset, uint addend, uint stride, uint immediate, bool address)\n{\n";
    text += "    const uint mapStart = " + field(Abi::TableMapStart) + ";\n";
    text += "    const uint keys = " + field(Abi::TableKeyCount) + ";\n";
    text += "    const uint sizeLow = " + field(Abi::TableSizeLow) + ";\n";
    text += "    const uint sizeHigh = " + field(Abi::TableSizeHigh) + ";\n";
    text += "    const uint baseLow = " + field(Abi::TableBaseLow) + ";\n";
    text += "    const uint baseHigh = " + field(Abi::TableBaseHigh) + ";\n";
    text += "    const uint outsideCode = " + field(Abi::TableOutsideCode) + ";\n";
    text += "    const uint tableFault = " + field(Abi::TableFault) + ";\n";
    text += "    const uint relative = offset - addend;\n";
    text += "    const uint record = relative / stride;\n";
    text += "    const bool inMap = relative - record * stride == 0u && record < keys;\n";
    text += "    const uint mapped = m[inMap ? mapStart + record : 0u];\n";
    text += "    aps5_table_word word;\n";
    text += "    if (address) {\n";
    text += "        word.code = tableFault != 0u ? tableFault : (inMap ? mapped : " + outside + ");\n";
    text += "        const uint firstLow = baseLow + (offset & ~3u);\n";
    text += "        const uint firstCarry = firstLow < baseLow ? 1u : 0u;\n";
    text += "        const uint aligned = immediate & ~3u;\n";
    text += "        word.lo = firstLow + aligned;\n";
    text += "        const uint secondCarry = word.lo < firstLow ? 1u : 0u;\n";
    text += "        word.hi = baseHigh + ((aligned & 0x80000000u) != 0u ? 0xffffffffu : 0u) + firstCarry + secondCarry;\n";
    text += "        return word;\n";
    text += "    }\n";
    text += "    const uint sum = offset + immediate;\n";
    text += "    const uint byte = sum & ~3u;\n";
    text += "    const bool inRange = sum >= offset && (sizeHigh != 0u || byte < (sizeLow & ~3u));\n";
    text += "    word.code = tableFault != 0u ? tableFault : (inMap ? mapped : (inRange ? " + outside + " : outsideCode));\n";
    text += "    word.lo = baseLow + byte;\n";
    text += "    word.hi = baseHigh + (word.lo < baseLow ? 1u : 0u);\n";
    text += "    return word;\n}\n\n";
    text += "static inline aps5_table_word aps5_table_pointer(device const uint* m, uint header, uint pointerLow, uint pointerHigh)\n{\n";
    text += "    const uint mapStart = " + field(Abi::TableMapStart) + ";\n";
    text += "    const uint storedCount = " + field(Abi::TableKeyCount) + ";\n";
    text += "    const uint fault = " + field(Abi::TableFault) + ";\n";
    text += "    const uint count = storedCount <= " + Hex(Abi::MaxParentKeys) + " && fault == 0u ? storedCount : 0u;\n";
    text += "    uint lower = 0u;\n";
    text += "    uint upper = count;\n";
    text += "    while (lower < upper) {\n";
    text += "        const uint middle = lower + ((upper - lower) >> 1u);\n";
    text += "        const uint record = mapStart + middle * " + Hex(Abi::PointerRecordWords) + ";\n";
    text += "        const uint low = m[record];\n";
    text += "        const uint high = m[record + 1u];\n";
    text += "        const bool less = high < pointerHigh || (high == pointerHigh && low < pointerLow);\n";
    text += "        lower = less ? middle + 1u : lower;\n";
    text += "        upper = less ? upper : middle;\n";
    text += "    }\n";
    text += "    const bool inBounds = lower < count;\n";
    text += "    const uint selected = inBounds ? mapStart + lower * " + Hex(Abi::PointerRecordWords) + " : header;\n";
    text += "    const bool same = m[selected] == pointerLow && m[selected + 1u] == pointerHigh;\n";
    text += "    const uint missing = pointerLow == 0u && pointerHigh == 0u ? " + field(Abi::TableOutsideCode) + " : " + outside + ";\n";
    text += "    aps5_table_word word;\n";
    text += "    word.code = fault != 0u ? fault : (inBounds && same ? m[selected + 2u] : missing);\n";
    text += "    word.lo = pointerLow;\n";
    text += "    word.hi = pointerHigh;\n";
    text += "    return word;\n}\n\n";
    return text;
}

constexpr std::uint32_t NoCubeMode = ~0u;
constexpr std::uint32_t VertexSubgroupStage = 0x1u;
constexpr std::uint32_t PixelSubgroupStage = 0x10u;
constexpr std::uint32_t ColorTargets = 8u;
constexpr std::uint32_t MaxClipDistances = 8u;

constexpr std::string_view InterpolatePrelude = R"MSL(
struct aps5_decoded
{
    uint sign;
    ulong mantissa;
    int exponent;
    bool zero;
};

static inline int aps5_msb32(uint value)
{
    return value != 0u ? int(31u - clz(value)) : -1;
}

static inline int aps5_msb64(ulong value)
{
    const uint high = uint(value >> 32u);
    return high != 0u ? aps5_msb32(high) + 32 : aps5_msb32(uint(value));
}

static inline uint aps5_flush_denormal(uint bits, bool flush, uint smallestNormal)
{
    const uint magnitude = bits & 0x7fffffffu;
    return flush && magnitude != 0u && magnitude < smallestNormal ? (bits & 0x80000000u) : bits;
}

static inline bool aps5_nan32(uint bits)
{
    return (bits & 0x7fffffffu) > 0x7f800000u;
}

static inline bool aps5_infinite32(uint bits)
{
    return (bits & 0x7fffffffu) == 0x7f800000u;
}

static inline bool aps5_nonfinite32(uint bits)
{
    return (bits & 0x7f800000u) == 0x7f800000u;
}

static inline aps5_decoded aps5_decode(uint bits)
{
    const uint field = (bits >> 23u) & 0xffu;
    const uint fraction = bits & 0x007fffffu;
    const bool normal = field != 0u;
    aps5_decoded decoded;
    decoded.sign = bits >> 31u;
    decoded.mantissa = ulong(normal ? (fraction | 0x00800000u) : fraction);
    decoded.exponent = int(normal ? field : 1u) - 150;
    decoded.zero = (bits & 0x7fffffffu) == 0u;
    return decoded;
}

static inline ulong aps5_normalize(ulong mantissa, int exponent, thread int& shiftedExponent)
{
    const int shift = 62 - aps5_msb64(mantissa);
    shiftedExponent = exponent - shift;
    return mantissa << ulong(shift);
}

static inline float aps5_interpolate(float deltaValue, float coordinateValue, float baseValue, bool halfResult, uint mode)
{
    const bool quietNans = halfResult || (mode & 1u) != 0u;
    const bool flush32 = (mode & 2u) != 0u;
    const bool flush16 = (mode & 4u) != 0u;
    const uint rounding16 = halfResult ? (mode >> 3u) & 3u : 0u;
    const uint delta = aps5_flush_denormal(as_type<uint>(deltaValue), flush16, 0x38800000u);
    const uint coordinate = aps5_flush_denormal(as_type<uint>(coordinateValue), flush32, 0x00800000u);
    const uint base = halfResult ? aps5_flush_denormal(as_type<uint>(baseValue), flush32, 0x00800000u) : aps5_flush_denormal(as_type<uint>(baseValue), flush16, 0x38800000u);
    const aps5_decoded d = aps5_decode(delta);
    const aps5_decoded c = aps5_decode(coordinate);
    const aps5_decoded b = aps5_decode(base);
    const uint productSign = d.sign ^ c.sign;
    const bool productZero = d.zero || c.zero;
    int productExponent = 0;
    int baseExponent = 0;
    const ulong product = aps5_normalize(d.mantissa * c.mantissa, d.exponent + c.exponent, productExponent);
    const ulong addend = aps5_normalize(b.mantissa, b.exponent, baseExponent);
    const bool productLeads = b.zero || (!productZero && productExponent >= baseExponent);
    const ulong leading = productLeads ? product : addend;
    const ulong trailing = productLeads ? (b.zero ? 0ul : addend) : (productZero ? 0ul : product);
    const int exponent = productLeads ? productExponent : baseExponent;
    const uint leadingSign = productLeads ? productSign : b.sign;
    const uint trailingSign = productLeads ? b.sign : productSign;
    const int distance = clamp(exponent - (productLeads ? baseExponent : productExponent), 0, 63);
    const bool lost = (trailing & ((1ul << ulong(distance)) - 1ul)) != 0ul;
    const ulong aligned = (trailing >> ulong(distance)) | (lost ? 1ul : 0ul);
    const bool sameSign = leadingSign == trailingSign;
    const bool leadingLarger = leading >= aligned;
    const ulong magnitude = sameSign ? leading + aligned : (leadingLarger ? leading - aligned : aligned - leading);
    const uint sign = sameSign || leadingLarger ? leadingSign : trailingSign;
    const int precision = halfResult ? 11 : 24;
    const int smallestStep = halfResult ? -24 : -149;
    const int top = aps5_msb64(magnitude) + exponent;
    const int step = max(top - (precision - 1), smallestStep);
    const int drop = step - exponent;
    const bool kept = drop <= 0;
    const bool beyond = drop > 64;
    const int dropped = clamp(drop, 1, 64);
    const bool whole = dropped == 64;
    const int shift = min(dropped, 63);
    const ulong widened = magnitude << ulong(clamp(-drop, 0, 63));
    const ulong truncated = whole ? 0ul : magnitude >> ulong(shift);
    const ulong remainder = whole ? magnitude : magnitude & ((1ul << ulong(shift)) - 1ul);
    const ulong halfway = 1ul << ulong(dropped - 1);
    const bool inexact = !kept && remainder != 0ul;
    bool increment = false;
    if (rounding16 == 0u) {
        const bool above = !beyond && remainder > halfway;
        const bool tie = !beyond && remainder == halfway;
        increment = !kept && (above || (tie && (truncated & 1ul) != 0ul));
    } else if (rounding16 == 1u) {
        increment = inexact && sign == 0u;
    } else if (rounding16 == 2u) {
        increment = inexact && sign == 1u;
    }
    const uint rounded = uint(kept ? widened : truncated + (increment ? 1ul : 0ul));
    const int roundedTop = aps5_msb32(rounded);
    const int biased = roundedTop + step + 127;
    const uint normalFraction = roundedTop > 23 ? rounded >> uint(clamp(roundedTop - 23, 0, 31)) : rounded << uint(clamp(23 - roundedTop, 0, 31));
    const uint normalBits = (uint(clamp(biased, 1, 254)) << 23u) | (normalFraction & 0x007fffffu);
    uint unsignedBits = biased >= 1 ? normalBits : rounded;
    unsignedBits = biased >= 255 ? 0x7f800000u : unsignedBits;
    unsignedBits = rounded == 0u ? 0u : unsignedBits;
    if (halfResult) {
        if (rounding16 == 0u) {
            unsignedBits = unsignedBits > 0x47800000u ? 0x47800000u : unsignedBits;
        } else {
            const bool negative = sign == 1u;
            uint limit = 0x477fe000u;
            if (rounding16 == 1u) limit = negative ? 0x477fe000u : 0x47800000u;
            if (rounding16 == 2u) limit = negative ? 0x47800000u : 0x477fe000u;
            unsignedBits = unsignedBits > 0x477fe000u ? limit : unsignedBits;
        }
    }
    const bool bothZero = productZero && b.zero;
    const uint zeroSign = rounding16 == 2u ? (bothZero ? (productSign | b.sign) : 1u) : (bothZero ? (productSign & b.sign) : 0u);
    const bool exactZero = magnitude == 0ul;
    const uint finite = (exactZero ? 0u : unsignedBits) | ((exactZero ? zeroSign : sign) << 31u);
    const bool invalidProduct = (aps5_infinite32(delta) && c.zero) || (d.zero && aps5_infinite32(coordinate));
    const bool productNan = aps5_nan32(delta) || aps5_nan32(coordinate) || invalidProduct;
    const bool productInfinite = !productNan && (aps5_infinite32(delta) || aps5_infinite32(coordinate));
    const bool sumNan = productNan || aps5_nan32(base) || (productInfinite && aps5_infinite32(base) && productSign != b.sign);
    const uint infinitySign = productInfinite ? productSign : b.sign;
    uint special = sumNan ? 0xffc00000u : ((infinitySign << 31u) | 0x7f800000u);
    const bool nonFinite = aps5_nonfinite32(delta) || aps5_nonfinite32(coordinate) || aps5_nonfinite32(base);
    const uint quiet = quietNans ? 0x00400000u : 0u;
    special = aps5_nan32(base) && !invalidProduct ? (base | quiet) : special;
    special = aps5_nan32(coordinate) ? (coordinate | quiet) : special;
    special = aps5_nan32(delta) ? (delta | quiet) : special;
    const uint result = nonFinite ? special : finite;
    return as_type<float>(halfResult ? aps5_flush_denormal(result, (mode & 0x100u) != 0u, 0x38800000u) : aps5_flush_denormal(result, (mode & 0x80u) != 0u, 0x00800000u));
}
)MSL";

std::string ImagePrelude() {
    std::string text = "constant uint aps5_srgb[256] = {";
    for (std::size_t index = 0; index < SrgbToLinear.size(); ++index) text += (index % 8u == 0u ? "\n    " : " ") + Hex(SrgbToLinear[index]) + ",";
    text += "\n};\n";
    text += R"(template <typename T>
static inline T aps5_fenced(T image)
{
    image.fence();
    return image;
}

static inline uint aps5_swizzle(uint selector, uint4 components) {
    uint result = selector == 1u ? 1u : 0u;
    result = selector == 4u ? components.x : result;
    result = selector == 5u ? components.y : result;
    result = selector == 6u ? components.z : result;
    result = selector == 7u ? components.w : result;
    return result;
}
static inline __attribute__((always_inline)) uint4 aps5_swizzle_texel(uint4 selectors, uint4 components, uint one) {
    return uint4(selectors.x == 1u ? one : aps5_swizzle(selectors.x, components), selectors.y == 1u ? one : aps5_swizzle(selectors.y, components), selectors.z == 1u ? one : aps5_swizzle(selectors.z, components), selectors.w == 1u ? one : aps5_swizzle(selectors.w, components));
}
static inline __attribute__((always_inline)) uint4 aps5_component_constants(uint constants, uint4 value) {
    const uint4 kind = (uint4(constants) >> uint4(0u, 2u, 4u, 6u)) & 3u;
    return select(select(select(uint4(0u), uint4(1u), kind == 2u), uint4(0x3f800000u), kind == 3u), value, kind == 0u);
}
static inline uint aps5_unorm_bits(uint value, uint bits) {
    const uint maximum = (1u << bits) - 1u;
    const bool zero = value == 0u;
    const uint safe = zero ? 1u : value;
    const uint msb = 31u - clz(safe);
    const uint leading = (bits - 1u) - msb;
    const uint high = safe << leading;
    const uint low = safe >> (bits - leading);
    const uint rotated = (high | low) & maximum;
    uint pattern = rotated << (32u - bits);
    for (uint shift = bits; shift < 32u; shift *= 2u) pattern = pattern | (pattern >> shift);
    const uint round = (pattern >> 7u) & 1u;
    const uint rounded = (pattern >> 8u) + round;
    const uint exponent = (msb + (126u - bits)) << 23u;
    return zero ? 0u : exponent + rounded;
}
static inline uint aps5_ufloat_bits(uint raw, uint mantissaBits, float scale) {
    const uint mantissa = raw & ((1u << mantissaBits) - 1u);
    const uint exponent = (raw >> mantissaBits) & 0x1fu;
    const uint mantissa32 = mantissa << (23u - mantissaBits);
    const float normal = as_type<float>(((exponent + 112u) << 23u) | mantissa32);
    const float special = as_type<float>(0x7f800000u | mantissa32);
    const float subnormal = float(mantissa) * scale;
    const float finite = exponent == 0u ? subnormal : normal;
    return as_type<uint>(exponent == 31u ? special : finite);
}
static inline uint aps5_ufloat6e4_bits(uint raw, float scale) {
    const uint mantissa = raw & 0x3fu;
    const uint exponent = (raw >> 6u) & 0xfu;
    const float normal = as_type<float>(((exponent + 120u) << 23u) | (mantissa << 17u));
    const float subnormal = float(mantissa) * scale;
    return as_type<uint>(exponent == 0u ? subnormal : normal);
}
static inline float4 aps5_srgb_decode(float4 color) {
    float4 result;
    for (uint index = 0u; index < 4u; ++index) result[index] = as_type<float>(aps5_srgb[min(uint(color[index] * 255.0f + 0.5f), 255u)]);
    return result;
}
static inline uint aps5_fmask_layout(uint format) {
    uint layout = 0u;
)";
    for (auto value = static_cast<std::uint32_t>(IrBufferFormat::Fmask8_S2_F1); value <= static_cast<std::uint32_t>(IrBufferFormat::Fmask64_S16_F8); ++value) {
        const auto fmask = FmaskLayoutOf(static_cast<IrBufferFormat>(value));
        if (!fmask.has_value()) continue;
        text += "    layout = format == " + Hex(value) + " ? " + Hex(fmask->sampleBits | (fmask->samples << 8u) | (fmask->fragments << 16u)) + " : layout;\n";
    }
    text += "    return layout;\n}\n";
    text += R"(static inline uint4 aps5_fmask_expand(uint4 texel, uint format, uint4 selectors) {
    const uint layout = aps5_fmask_layout(format);
    const uint sampleBits = layout & 0xffu;
    const uint samples = (layout >> 8u) & 0xffu;
    const uint fragments = layout >> 16u;
    const uint fragmentMask = fragments - 1u;
    uint expandedLow = 0u;
    uint expandedHigh = 0u;
    for (uint sample = 0u; sample < 16u; ++sample) {
        const uint offset = sampleBits * sample;
        const uint shift = offset & 31u;
        const uint field = offset >= 32u ? extract_bits(texel.y, shift, sampleBits) : extract_bits(texel.x, shift, sampleBits);
        const uint index = field & fragmentMask;
        const uint nibbleValue = (field & fragments) != 0u ? (index | 8u) : index;
        const uint nibble = (sample < samples ? nibbleValue : 0u) & 0xfu;
        if (sample < 8u) expandedLow = expandedLow | (nibble << ((sample & 7u) * 4u));
        else expandedHigh = expandedHigh | (nibble << ((sample & 7u) * 4u));
    }
    const bool replicate = format != )" + Hex(static_cast<std::uint32_t>(IrBufferFormat::Fmask8_S2_F2)) + R"(;
    const uint firstShift = replicate ? ((samples * 4u) & 31u) : 0u;
    const uint secondShift = replicate ? ((samples * 8u) & 31u) : 0u;
    uint replicatedLow = expandedLow | (expandedLow << firstShift);
    replicatedLow = replicatedLow | (replicatedLow << secondShift);
    const bool wide = samples > 8u;
    const uint4 components = uint4(replicatedLow, expandedHigh, wide ? replicatedLow : 0u, wide ? expandedHigh : 0u);
    return uint4(aps5_swizzle(selectors.x, components), aps5_swizzle(selectors.y, components), aps5_swizzle(selectors.z, components), aps5_swizzle(selectors.w, components));
}

)";
    return text;
}

constexpr const char* PrivatePrelude = R"(
static inline bool aps5_private_in(uint limit, uint a, uint bytes)
{
    return a <= 0xffffffffu - (bytes - 1u) && ((a + (bytes - 1u)) >> 2u) < limit;
}

static inline uint aps5_private_load(thread uint* scratch, uint limit, uint a, uint bytes)
{
    if (!aps5_private_in(limit, a, bytes)) return 0u;
    if ((a & 3u) + bytes <= 4u) {
        const uint word = scratch[a >> 2u];
        return bytes == 4u ? word : (word >> ((a & 3u) << 3u)) & (bytes == 1u ? 0xffu : 0xffffu);
    }
    uint value = 0u;
    for (uint byte = 0u; byte < bytes; ++byte) value |= ((scratch[(a + byte) >> 2u] >> (((a + byte) & 3u) << 3u)) & 0xffu) << (byte << 3u);
    return value;
}

static inline void aps5_private_part(thread uint* scratch, uint a, uint value, uint bits)
{
    const uint shift = (a & 3u) << 3u;
    const uint mask = (bits == 8u ? 0xffu : 0xffffu) << shift;
    scratch[a >> 2u] = (scratch[a >> 2u] & ~mask) | ((value << shift) & mask);
}

static inline void aps5_private_store(thread uint* scratch, uint limit, uint a, uint value, uint bytes)
{
    if (!aps5_private_in(limit, a, bytes)) return;
    if ((a & 3u) + bytes <= 4u) {
        if (bytes == 4u) scratch[a >> 2u] = value;
        else aps5_private_part(scratch, a, value, bytes << 3u);
        return;
    }
    for (uint byte = 0u; byte < bytes; ++byte) aps5_private_part(scratch, a + byte, value >> (byte << 3u), 8u);
}

static inline uint aps5_scratch_address(uint low, uint high, ulong offset)
{
    const ulong sum = ((ulong(high) << 32u) | ulong(low)) + offset;
    return uint(sum >> 32u) == 0u ? uint(sum) : 0xffffffffu;
}

static inline uint aps5_scratch_load(thread uint* scratch, uint limit, uint a, uint bits)
{
    if ((a >> 2u) >= limit) return 0u;
    const uint word = scratch[a >> 2u];
    return bits == 32u ? word : (word >> ((a & 3u) << 3u)) & (bits == 8u ? 0xffu : 0xffffu);
}

static inline void aps5_scratch_store(thread uint* scratch, uint limit, uint a, uint value, uint bits)
{
    if ((a >> 2u) >= limit) return;
    if (bits == 32u) scratch[a >> 2u] = value;
    else aps5_private_part(scratch, a, value, bits);
}
)";

constexpr const char* LdsPartPrelude = R"(
typedef ushort aps5_lds_half __attribute__((may_alias));

static inline void aps5_lds_store_part(threadgroup uint* lds, uint a, uint value, uint bits)
{
    threadgroup uchar* const bytes = reinterpret_cast<threadgroup uchar*>(lds);
    if (bits == 16u && (a & 1u) == 0u) {
        *reinterpret_cast<threadgroup aps5_lds_half*>(bytes + a) = ushort(value);
        return;
    }
    bytes[a] = uchar(value);
    if (bits == 16u && (a & 3u) != 3u) bytes[a + 1u] = uchar(value >> 8u);
}
)";

constexpr const char* FlatLdsPrelude = R"(
static inline bool aps5_flat_lds_in(uint limit, uint a, uint bytes)
{
    return a <= 0xffffffffu - (bytes - 1u) && ((a + (bytes - 1u)) >> 2u) < limit;
}

static inline uint aps5_flat_lds_load(threadgroup uint* lds, uint limit, uint a, uint bytes)
{
    if (!aps5_flat_lds_in(limit, a, bytes)) return 0u;
    if ((a & 3u) + bytes <= 4u) {
        const uint word = lds[a >> 2u];
        return bytes == 4u ? word : extract_bits(word, (a & 3u) << 3u, bytes << 3u);
    }
    uint value = 0u;
    for (uint byte = 0u; byte < bytes; ++byte) value |= extract_bits(lds[(a + byte) >> 2u], ((a + byte) & 3u) << 3u, 8u) << (byte << 3u);
    return value;
}

static inline void aps5_flat_lds_store(threadgroup uint* lds, uint limit, uint a, uint value, uint bytes)
{
    if (!aps5_flat_lds_in(limit, a, bytes)) return;
    if ((a & 3u) + bytes <= 4u) {
        if (bytes == 4u) lds[a >> 2u] = value;
        else aps5_lds_store_part(lds, a, value, bytes << 3u);
        return;
    }
    for (uint byte = 0u; byte < bytes; ++byte) aps5_lds_store_part(lds, a + byte, value >> (byte << 3u), 8u);
}

static inline uint aps5_lds_cas(threadgroup atomic_uint* pointer, uint expected, uint desired)
{
    uint observed = expected;
    while (!atomic_compare_exchange_weak_explicit(pointer, &observed, desired, memory_order_relaxed, memory_order_relaxed)) {
        if (observed != expected) return observed;
        observed = expected;
    }
    return expected;
}
)";

std::string BdaPrelude(bool pages) {
    using namespace BdaAbi;
    const auto word = [](std::uint32_t value) { return Decimal(value) + "u"; };
    std::string text = R"(
struct aps5_bda {
    device uint* table;
    uint words;
    device uint* fault;
    uint stage;
    uint pages;
};

device atomic_uint* aps5_word(device uint* words, uint index)
{
    return reinterpret_cast<device atomic_uint*>(words + index);
}

device atomic_uint* aps5_device_word(ulong address)
{
    return reinterpret_cast<device atomic_uint*>(address);
}

ulong aps5_u64(device const uint* words, uint index)
{
    return ulong(words[index]) | (ulong(words[index + 1u]) << 32u);
}

uint aps5_cas(device atomic_uint* pointer, uint expected, uint desired)
{
    uint observed = expected;
    while (!atomic_compare_exchange_weak_explicit(pointer, &observed, desired, memory_order_relaxed, memory_order_relaxed)) {
        if (observed != expected) return observed;
        observed = expected;
    }
    return expected;
}

void aps5_bda_fault(aps5_bda b, uint reason, ulong address, uint bytes, uint pc)
{
    const uint previous = atomic_fetch_or_explicit(aps5_word(b.fault, CLAIM), reason != UNALIGNED ? 3u : 1u, memory_order_relaxed);
    const bool won = (previous & 1u) == 0u;
    const uint discard = DISCARD;
    b.fault[won ? 1u : discard] = reason;
    b.fault[won ? 2u : discard] = uint(address);
    b.fault[won ? 3u : discard] = uint(address >> 32u);
    b.fault[won ? 4u : discard] = bytes;
    b.fault[won ? 5u : discard] = b.stage;
    b.fault[won ? 6u : discard] = pc;
    b.fault[won ? 0u : discard] = READY;
}

ulong aps5_store_page(aps5_bda b, ulong address, uint bytes, ulong result, uint permissions, bool writes)
{
    const ulong pool = aps5_u64(b.fault, POOL_WORD);
    const ulong base = aps5_u64(b.fault, BASE_WORD);
    const uint slots = b.fault[SLOTS_WORD];
    const uint offset = uint(address & PAGE_MASK);
    const bool fits = offset + bytes <= PAGE_BYTES;
    uint found = NO_PAGE;
    if (pool != 0ul && slots > 1u && fits && address >= base) {
        const uint key = uint((address - base) >> PAGE_SHIFT) + 1u;
        const uint hash = (key * 0x9e3779b1u) >> (32u - ctz(slots));
        const uint comparator = writes ? 0u : key;
        bool done = false;
        for (uint probe = 0u; !done && probe < PAGE_PROBES; ++probe) {
            const uint slot = (hash + probe) & (slots - 1u);
            const uint previous = aps5_cas(aps5_device_word(pool + (ulong(slot) << 2u)), comparator, key);
            const bool empty = previous == 0u;
            const bool hit = previous == key || (writes && empty);
            if (hit) found = slot;
            done = hit || empty;
        }
    }
    const bool hit = found != NO_PAGE;
    if (writes && fits && !hit) atomic_store_explicit(aps5_word(b.fault, PAGE_OVERFLOW_WORD), 1u, memory_order_relaxed);
    if (writes && hit && (permissions & MASKED) != 0u) {
        const ulong first = ulong(slots) + ulong(found) * MASK_WORDS + ulong(offset >> 5u);
        const ulong bits = ((1ul << ulong(bytes)) - 1ul) << ulong(offset & 31u);
        atomic_fetch_or_explicit(aps5_device_word(pool + (first << 2u)), uint(bits), memory_order_relaxed);
        const uint high = uint(bits >> 32u);
        if (high != 0u) atomic_fetch_or_explicit(aps5_device_word(pool + ((first + 1ul) << 2u)), high, memory_order_relaxed);
    }
    const ulong page = pool + ((ulong(slots) * (1ul + MASK_WORDS) + ulong(found) * PAGE_WORDS) << 2u);
    const ulong redirected = (hit && (permissions & SPILL) != 0u) ? page + ulong(offset) : result;
    const bool failed = writes ? !hit : !fits;
    return failed ? 0ul : redirected;
}

ulong aps5_bda_lookup(aps5_bda b, ulong address, uint bytes, uint pc, uint permission, bool record)
{
    uint reason = 0u;
    ulong result = 0ul;
    const ulong end = address + ulong(bytes);
    if (b.words < 4u) {
        reason = INVALID_TABLE;
    } else {
        const uint count = b.table[1];
        const uint available = b.words - 4u;
        if (b.table[0] != VERSION || b.table[2] != ENTRY_BYTES || b.table[3] != 0u || (available & 7u) != 0u || count != (available >> 3u)) {
            reason = INVALID_TABLE;
        } else if (bytes == 0u || end <= address) {
            reason = OVERFLOW;
        } else {
            uint lower = 0u;
            uint upper = count;
            while (lower < upper) {
                const uint middle = lower + ((upper - lower) >> 1u);
                if (address < aps5_u64(b.table, 4u + middle * 8u)) upper = middle;
                else lower = middle + 1u;
            }
            if (lower == 0u) {
                reason = UNMAPPED;
            } else {
                const uint entry = 4u + (lower - 1u) * 8u;
                const ulong begin = aps5_u64(b.table, entry);
                const ulong finish = aps5_u64(b.table, entry + 2u);
                const ulong base = aps5_u64(b.table, entry + 4u);
                const uint permissions = b.table[entry + 6u];
                result = base + (address - begin);
                const ulong deviceEnd = result + ulong(bytes);
                if (b.table[entry + 7u] != 0u || begin >= finish) reason = INVALID_TABLE;
                else if (end > finish) reason = UNMAPPED;
                else if ((permissions & permission) != permission) reason = PERMISSION;
                else if (base == 0ul) reason = INVALID_TABLE;
                else if (result < base || deviceEnd <= result) reason = OVERFLOW;
                else if (PAGES) {
                    const bool writes = (permission & WRITE) != 0u;
                    if ((permissions & (writes ? (SPILL | MASKED) : SPILL)) != 0u) {
                        result = b.pages != 0u ? aps5_store_page(b, address, bytes, result, permissions, writes) : 0ul;
                        if (result == 0ul) reason = STORE_PAGES;
                    }
                }
            }
        }
    }
    if (reason == 0u) return result;
    if (record) aps5_bda_fault(b, reason, address, bytes, pc);
    return 0ul;
}

ulong aps5_bda_move(aps5_bda b, ulong address, ulong magnitude, bool subtract, uint pc, thread bool& stop)
{
    const ulong result = subtract ? address - magnitude : address + magnitude;
    const bool overflow = subtract ? magnitude > address : result < address;
    if (overflow) {
        aps5_bda_fault(b, OVERFLOW, address, 0u, pc);
        stop = true;
    }
    return result;
}

ulong aps5_bda_offset(aps5_bda b, ulong address, uint offset, uint pc, thread bool& stop)
{
    const bool negative = as_type<int>(offset) < 0;
    return aps5_bda_move(b, address, ulong(negative ? 0u - offset : offset), negative, pc, stop);
}

void aps5_bda_overflow(aps5_bda b, ulong address, uint bytes, uint pc, thread bool& stop)
{
    if (address > 0xfffffffffffffffful - ulong(bytes)) {
        aps5_bda_fault(b, OVERFLOW, address, bytes, pc);
        stop = true;
    }
}

uint aps5_bda_byte(aps5_bda b, ulong address, uint pc, bool ordered, thread bool& stop)
{
    const ulong physical = aps5_bda_lookup(b, address, 1u, pc, READ, true);
    if (physical == 0ul) {
        stop = true;
        return 0u;
    }
    if (ordered) return uint(*reinterpret_cast<APS5_COHERENT device uchar*>(physical));
    return uint(*reinterpret_cast<device uchar*>(physical));
}

uint aps5_bda_bytes(aps5_bda b, ulong address, uint count, uint pc, bool ordered, thread bool& stop)
{
    uint result = 0u;
    for (uint byte = 0u; byte < count && !stop; ++byte) result |= aps5_bda_byte(b, address + ulong(byte), pc, ordered, stop) << (byte << 3u);
    return result;
}

uint aps5_bda_dword(aps5_bda b, ulong address, uint pc, bool ordered, bool probe, thread bool& stop)
{
    aps5_bda_overflow(b, address, 4u, pc, stop);
    if (stop) return 0u;
    if (ordered && probe) {
        const ulong physical = aps5_bda_lookup(b, address, 4u, pc, READ, false);
        if (physical != 0ul && (physical & 3ul) == 0ul) return atomic_load_explicit(aps5_device_word(physical), memory_order_relaxed);
    }
    return aps5_bda_bytes(b, address, 4u, pc, ordered, stop);
}

uint4 aps5_bda_read(aps5_bda b, ulong address, uint offset, uint used, uint pc, bool ordered, bool probe, thread bool& stop)
{
    uint4 values = uint4(0u);
    const uint first = ctz(used);
    const uint last = 31u - clz(used);
    const ulong firstAddress = aps5_bda_offset(b, address, offset + first * 4u, pc, stop);
    if (stop) return values;
    ulong physical = 0ul;
    if (probe) physical = aps5_bda_lookup(b, firstAddress, (last + 1u) * 4u - first * 4u, pc, READ, false);
    if (physical != 0ul && (physical & 3ul) == 0ul) {
        for (uint dword = first; dword <= last; ++dword) {
            if ((used & (1u << dword)) == 0u) continue;
            const ulong at = physical + ulong(dword * 4u - first * 4u);
            values[dword] = ordered ? atomic_load_explicit(aps5_device_word(at), memory_order_relaxed) : *reinterpret_cast<device uint*>(at);
        }
        return values;
    }
    for (uint dword = first; dword <= last && !stop; ++dword) {
        if ((used & (1u << dword)) == 0u) continue;
        const ulong at = dword == first ? firstAddress : aps5_bda_offset(b, address, offset + dword * 4u, pc, stop);
        if (stop) break;
        values[dword] = aps5_bda_dword(b, at, pc, ordered, probe, stop);
    }
    return values;
}

void aps5_bda_note(aps5_bda b, ulong address)
{
    const uint key = uint(address >> CHUNK_SHIFT) + 1u;
    const uint bit = 1u << (uint(address >> WRITTEN_PAGE_SHIFT) & (CHUNK_PAGES - 1u));
    const uint hash = (key * 0x9e3779b1u) >> HASH_SHIFT;
    bool done = false;
    for (uint probe = 0u; !done && probe < WRITTEN_PROBES; ++probe) {
        const uint slot = (hash + probe) & (WRITTEN_SLOTS - 1u);
        const uint keyWord = SLOTS_BASE + (slot << 1u);
        const uint current = atomic_load_explicit(aps5_word(b.fault, keyWord), memory_order_relaxed);
        done = current == key;
        if (!done) {
            const uint previous = aps5_cas(aps5_word(b.fault, keyWord), 0u, key);
            const bool claimed = previous == 0u;
            done = claimed || previous == key;
            if (claimed) {
                const uint index = atomic_fetch_add_explicit(aps5_word(b.fault, COUNT_WORD), 1u, memory_order_relaxed);
                atomic_store_explicit(aps5_word(b.fault, LIST_WORD + index), slot, memory_order_relaxed);
            }
        }
        if (done) {
            const uint mask = atomic_load_explicit(aps5_word(b.fault, keyWord + 1u), memory_order_relaxed);
            if ((mask & bit) == 0u) atomic_fetch_or_explicit(aps5_word(b.fault, keyWord + 1u), bit, memory_order_relaxed);
        }
    }
    if (!done) atomic_store_explicit(aps5_word(b.fault, OVERFLOW_WORD), 1u, memory_order_relaxed);
}

void aps5_bda_store_at(aps5_bda b, ulong address, uint bytes, uint value, uint pc, bool ordered)
{
    const ulong physical = aps5_bda_lookup(b, address, bytes, pc, WRITE, true);
    if (physical == 0ul) return;
    if (bytes == 1u) {
        if (ordered) *reinterpret_cast<APS5_COHERENT device uchar*>(physical) = uchar(value);
        else *reinterpret_cast<device uchar*>(physical) = uchar(value);
    } else {
        if (ordered) *reinterpret_cast<APS5_COHERENT device uint*>(physical) = value;
        else *reinterpret_cast<device uint*>(physical) = value;
    }
    aps5_bda_note(b, address);
}

void aps5_bda_store(aps5_bda b, ulong address, uint value, uint bytes, uint pc, bool ordered)
{
    if (bytes == 4u && (address & 3ul) == 0ul) {
        aps5_bda_store_at(b, address, 4u, value, pc, ordered);
        return;
    }
    for (uint byte = 0u; byte < bytes; ++byte) aps5_bda_store_at(b, address + ulong(byte), 1u, value >> (byte << 3u), pc, ordered);
}
)";
    const std::pair<const char*, std::string> names[] = {
        {"CLAIM", word(offsetof(Fault, claim) / 4u)},
        {"DISCARD", word(offsetof(Fault, discard) / 4u)},
        {"READY", word(static_cast<std::uint32_t>(FaultState::Ready))},
        {"UNALIGNED", word(static_cast<std::uint32_t>(FaultReason::Unaligned))},
        {"INVALID_TABLE", word(static_cast<std::uint32_t>(FaultReason::InvalidTable))},
        {"OVERFLOW_WORD", word(WrittenOverflowWord)},
        {"OVERFLOW", word(static_cast<std::uint32_t>(FaultReason::Overflow))},
        {"UNMAPPED", word(static_cast<std::uint32_t>(FaultReason::Unmapped))},
        {"PERMISSION", word(static_cast<std::uint32_t>(FaultReason::Permission))},
        {"STORE_PAGES", word(static_cast<std::uint32_t>(FaultReason::StorePages))},
        {"POOL_WORD", word(StorePagesWord)},
        {"BASE_WORD", word(StorePageBaseWord)},
        {"SLOTS_WORD", word(StorePageSlotsWord)},
        {"PAGE_OVERFLOW_WORD", word(StorePageOverflowWord)},
        {"PAGE_MASK", Decimal(StorePageBytes - 1u) + "ul"},
        {"PAGE_BYTES", word(StorePageBytes)},
        {"PAGE_SHIFT", word(StorePageShift)},
        {"PAGE_PROBES", word(StorePageProbes)},
        {"NO_PAGE", word(StorePageNone)},
        {"MASK_WORDS", Decimal(StoreMaskWords) + "ul"},
        {"PAGE_WORDS", Decimal(StorePageWords) + "ul"},
        {"MASKED", word(Masked)},
        {"SPILL", word(Spill)},
        {"VERSION", word(Version)},
        {"ENTRY_BYTES", word(sizeof(Range))},
        {"PAGES", pages ? "true" : "false"},
        {"WRITE", word(Write)},
        {"READ", word(Read)},
        {"CHUNK_SHIFT", word(WrittenChunkShift)},
        {"WRITTEN_PAGE_SHIFT", word(WrittenPageShift)},
        {"CHUNK_PAGES", word(WrittenChunkPages)},
        {"HASH_SHIFT", word(32u - static_cast<std::uint32_t>(std::countr_zero(WrittenPageSlots)))},
        {"WRITTEN_PROBES", word(WrittenPageProbes)},
        {"WRITTEN_SLOTS", word(WrittenPageSlots)},
        {"SLOTS_BASE", word(WrittenSlotsWord)},
        {"COUNT_WORD", word(WrittenCountWord)},
        {"LIST_WORD", word(WrittenListWord)},
    };
    for (const auto& [name, value] : names) {
        const std::string key(name);
        for (std::size_t at = 0; (at = text.find(key, at)) != std::string::npos;) {
            const bool before = at == 0 || !(std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '_');
            const bool after = at + key.size() >= text.size() || !(std::isalnum(static_cast<unsigned char>(text[at + key.size()])) || text[at + key.size()] == '_');
            if (before && after) {
                text.replace(at, key.size(), value);
                at += value.size();
            } else {
                at += key.size();
            }
        }
    }
    return text;
}

std::string TypeName(IrType type) {
    switch (type) {
    case IrType::U1: return "bool";
    case IrType::U8:
    case IrType::U16:
    case IrType::F16:
    case IrType::U32:
    case IrType::S32: return "uint";
    case IrType::F32: return "float";
    case IrType::U64:
    case IrType::Vec2U32: return "uint2";
    case IrType::Vec3U32: return "uint3";
    case IrType::Vec4U32: return "uint4";
    case IrType::Vec2F32: return "float2";
    default: throw MslNotYet("value type " + Decimal(static_cast<std::uint32_t>(type)));
    }
}

constexpr std::string_view RectangleVertex = R"MSL(
constant uint aps5_rect_corners[6] = {0u, 1u, 2u, 2u, 1u, 3u};

struct aps5_rect {
    float3 weight;
    float4 fourth;
    uint corner;
    bool valid;
    bool empty;
};

template<typename T>
static inline T aps5_rect_mix(T a, T b, T c, float3 weight)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return a * weight.x + (b * weight.y + c * weight.z);
}

static inline bool aps5_rect_finite(float4 value)
{
    return all((as_type<uint4>(value) & 0x7f800000u) != 0x7f800000u);
}

static inline aps5_rect aps5_rectangle(float4 a, float4 b, float4 c)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    const bool2 ab = a.xy == b.xy;
    const bool2 bc = b.xy == c.xy;
    const bool2 ca = c.xy == a.xy;
    const bool3 corner = bool3((ab.x && ca.y) || (ab.y && ca.x), (bc.x && ab.y) || (bc.y && ab.x), (ca.x && bc.y) || (ca.y && bc.x));
    aps5_rect result;
    result.weight = select(float3(1.0f), float3(-1.0f), corner);
    result.fourth = aps5_rect_mix(a, b, c, result.weight);
    result.corner = corner.y ? 1u : corner.z ? 2u : 0u;
    const bool single = uint(corner.x) + uint(corner.y) + uint(corner.z) == 1u;
    result.valid = single && aps5_rect_finite(a) && aps5_rect_finite(b) && aps5_rect_finite(c) && a.w > 0.0f && a.w == b.w && a.w == c.w && aps5_rect_finite(result.fourth);
    result.empty = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) == 0.0f;
    return result;
}

)MSL";

constexpr std::string_view VertexFetch = R"MSL(
template<uint N, typename T>
static inline vec<T, 4> aps5_fetch_filled(vec<T, 4> value)
{
    for (uint i = N; i < 4u; ++i) value[i] = T(i == 3u ? 1 : 0);
    return value;
}

template<typename S, uint N>
static inline uint aps5_fetch_packed(device const uchar* data, uint first)
{
    const auto elements = reinterpret_cast<device const S*>(data);
    uint packed = 0u;
    for (uint i = first; i < N && (i - first) * sizeof(S) < 4u; ++i) packed |= uint(elements[i]) << ((i - first) * sizeof(S) * 8u);
    return packed;
}

template<typename S, typename T, uint N>
static inline vec<T, 4> aps5_fetch(device const uchar* data)
{
    const auto elements = reinterpret_cast<device const S*>(data);
    vec<T, 4> value(T(0), T(0), T(0), T(1));
    for (uint i = 0u; i < N; ++i) value[i] = T(elements[i]);
    return value;
}

template<uint N>
static inline float4 aps5_fetch_float32(device const uchar* data)
{
    const auto elements = reinterpret_cast<device const uint*>(data);
    uint4 value(0u, 0u, 0u, 0x3f800000u);
    for (uint i = 0u; i < N; ++i) value[i] = elements[i];
    return as_type<float4>(value);
}

template<uint N>
static inline float4 aps5_fetch_unorm8(device const uchar* data)
{
    return aps5_fetch_filled<N>(unpack_unorm4x8_to_float(aps5_fetch_packed<uchar, N>(data, 0u)));
}

template<uint N>
static inline float4 aps5_fetch_snorm8(device const uchar* data)
{
    return aps5_fetch_filled<N>(unpack_snorm4x8_to_float(aps5_fetch_packed<uchar, N>(data, 0u)));
}

template<uint N>
static inline float4 aps5_fetch_unorm16(device const uchar* data)
{
    return aps5_fetch_filled<N>(float4(unpack_unorm2x16_to_float(aps5_fetch_packed<ushort, N>(data, 0u)), unpack_unorm2x16_to_float(aps5_fetch_packed<ushort, N>(data, 2u))));
}

template<uint N>
static inline float4 aps5_fetch_snorm16(device const uchar* data)
{
    return aps5_fetch_filled<N>(float4(unpack_snorm2x16_to_float(aps5_fetch_packed<ushort, N>(data, 0u)), unpack_snorm2x16_to_float(aps5_fetch_packed<ushort, N>(data, 2u))));
}

static inline float4 aps5_fetch_unorm8_bgra(device const uchar* data)
{
    return aps5_fetch_unorm8<4u>(data).zyxw;
}

static inline float4 aps5_fetch_unorm10a2(device const uchar* data)
{
    return unpack_unorm10a2_to_float(*reinterpret_cast<device const uint*>(data));
}

static inline float4 aps5_fetch_snorm10a2(device const uchar* data)
{
    const int packed = *reinterpret_cast<device const int*>(data);
    return max(float4(float(extract_bits(packed, 0u, 10u)), float(extract_bits(packed, 10u, 10u)), float(extract_bits(packed, 20u, 10u)), float(packed >> 30)) * float4(0x1.00804p-9f, 0x1.00804p-9f, 0x1.00804p-9f, 1.0f), -1.0f);
}

static inline float4 aps5_fetch_float11_11_10(device const uchar* data)
{
    const uint packed = *reinterpret_cast<device const uint*>(data);
    return float4(float(as_type<half>(ushort((packed & 0x7ffu) << 4u))), float(as_type<half>(ushort(((packed >> 11u) & 0x7ffu) << 4u))), float(as_type<half>(ushort((packed >> 22u) << 5u))), 1.0f);
}

static inline float4 aps5_fetch_float9_9_9_5(device const uchar* data)
{
    const uint packed = *reinterpret_cast<device const uint*>(data);
    const float scale = as_type<float>(((packed >> 27u) + 103u) << 23u);
    return float4(float3(float(packed & 0x1ffu), float((packed >> 9u) & 0x1ffu), float((packed >> 18u) & 0x1ffu)) * scale, 1.0f);
}

template<typename T>
static inline void aps5_attribute(thread T& member, vec<T, 4> value)
{
    member = value.x;
}

template<typename T>
static inline void aps5_attribute(thread vec<T, 2>& member, vec<T, 4> value)
{
    member = value.xy;
}

template<typename T>
static inline void aps5_attribute(thread vec<T, 3>& member, vec<T, 4> value)
{
    member = value.xyz;
}

template<typename T>
static inline void aps5_attribute(thread vec<T, 4>& member, vec<T, 4> value)
{
    member = value;
}

)MSL";

std::string Zero(IrType type) {
    return TypeName(type) + "(0)";
}

class Emitter {
public:
    Emitter(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const CompiledBindingLayout& bindings, const ShaderTargetOptions& target) : program(program), inputInfo(inputInfo), bindings(bindings), target(target) {}

    MslProgram Emit() {
        CheckProgram();
        EmitRegion(0u, InvalidControlFlowId, false);
        if (vertexStage && (ldsDwords != 0u || usesGroup || usesLocal || usesIndex || usesGlobal || usesOrigin)) throw MslNotYet("workgroup state in a vertex function");
        if (pixelStage && flatLds && ldsDwords != 0u) throw MslNotYet("flat access beside LDS in a pixel function");
        if (pixelStage && (usesGroup || usesLocal || usesIndex || usesGlobal || usesOrigin)) throw MslNotYet("workgroup state in a pixel function");
        std::string meshEntry;
        MslProgram result;
        result.entryPoint = "main0";
        result.workgroup = hostWorkgroup;
        result.appends = AppendOutputs();
        result.storesMemory = StoresMemory();
        if (target.argumentTable) result.argumentTable = ArgumentTableLayoutFor(program.Metadata().bindings, program.Resources().stage);
        result.readsBarycentrics = ReadsBarycentrics();
        result.facts = Facts();
        result.source.reserve(Prelude.size() + body.size() + 2048);
        result.source += Prelude;
        result.source += singleLaneHost ? OneLanePrelude : SimdLanePrelude;
        if (faults) result.source += BdaPrelude(program.Info().bdaWrites);
        if (!imageKinds.empty() || formatsBuffers) result.source += ImagePrelude();
        if (storesImages || halfComponents) result.source += StorePrelude();
        if (halfComponents) result.source += HalfPrelude();
        if (atomicImages) result.source += MslImageAtomicPrelude();
        if (wordAtomics) result.source += MslWordAtomicPrelude();
        if (float64) result.source += MslFloat64Prelude();
        if (exactReciprocal) result.source += MslReciprocalPrelude();
        if (atomicLocks) result.source += MslAtomicLockPrelude();
        if (atomics64) result.source += MslAtomic64Prelude();
        if (tables) result.source += TablePrelude();
        if (interpolates) result.source += InterpolatePrelude;
        if ((flatLds || ldsParts) && ldsDwords != 0u) result.source += LdsText(LdsPartPrelude);
        if (flatLds && ldsDwords != 0u) result.source += LdsText(FlatLdsPrelude);
        if (scratch) result.source += PrivatePrelude;
        result.source += Definitions();
        if (!mergeTextures.empty()) result.source += MslTargetMergePrelude();
        result.tessellationModes = MslTessellation::ModesWord(tess);
        if (tess.stage != MslTessellation::Stage::None) {
            if (tess.stage != MslTessellation::Stage::Control) result.source += VertexInterface();
            result.source += MslTessellation::Interface(tess);
            result.source += MslTessellation::Entry(tess);
            result.source += Parameters();
            result.source += ")\n{\n";
            if (tess.stage == MslTessellation::Stage::Evaluation) {
                result.source += "    aps5_vertex_out aps5_out = {};\n";
                if (!writesPointSize) result.source += "#if APS5_MSL_POINTS\n    aps5_out.point_size = 1.0f;\n#endif\n";
            }
            result.source += MslTessellation::Prologue(tess, ownerReturnsFirst);
        } else if (vertexStage) {
            result.source += VertexInterface();
            result.expandsRectLists = ExpandsRectLists();
            result.rectListRefusal = RectListRefusal();
            if (result.expandsRectLists) result.source += "#if APS5_MSL_RECT_LIST\nstatic aps5_vertex_out aps5_guest_vertex(" + Parameters(ParameterUse::GuestVertex) + ")\n#else\n";
            result.source += "APS5_VERTEX_RESULT main0(";
            result.source += Parameters();
            result.source += result.expandsRectLists ? ")\n#endif\n" : ")\n";
            result.source += "{\n    aps5_vertex_out aps5_out = {};\n";
            if (!writesPointSize) result.source += "#if APS5_MSL_POINTS\n    aps5_out.point_size = 1.0f;\n#endif\n";
            if (writesPointSize && inputInfo.vertex->pointList) result.source += "    aps5_out.point_size = " + FloatConstant(InitialPointSize()) + ";\n";
        } else if (pixelStage) {
            result.source += PixelInterface();
            result.source += "#if APS5_EARLY_TESTS\n[[early_fragment_tests]]\n#endif\n";
            result.source += "fragment aps5_pixel_out main0(";
            result.source += Parameters();
            if (ReadsBarycentrics() && pixelInputs.empty()) result.source += "\n#ifdef APS5_MSL_RECT_BARYCENTRIC\n, aps5_pixel_in aps5_in [[stage_in]]\n#endif\n";
            if (!usesPosition) result.source += std::string("\n#if APS5_MSL_DEPTH16\n") + (Parameters().empty() ? "" : ", ") + "float4 aps5_position [[position]]\n#endif\n";
            result.source += ")\n{\n    aps5_pixel_out aps5_out = {};\n";
            if (!mergeTextures.empty()) result.source += "    constant aps5_set0_slots& aps5_set0 = reinterpret_cast<constant aps5_set0_slots&>(aps5_merges);\n" + MslMergeDeclarations(*inputInfo.pixel);
            if (usesBarycentric) result.source += "#ifdef APS5_MSL_LAST_VERTEX_FIRST\n    aps5_barycentric = aps5_barycentric.yzx;\n#endif\n";
            if (usesLinearBarycentric) result.source += "#ifdef APS5_MSL_LAST_VERTEX_FIRST\n    aps5_linear_barycentric = aps5_linear_barycentric.yzx;\n#endif\n";
            if (ReadsBarycentrics()) result.source += RectListWeights();
            result.source += SampleInputs();
            if (!writesDepth) result.source += "#if APS5_MSL_DEPTH16\n    aps5_out.depth = aps5_position.z;\n#endif\n";
            if (readsHelper || writesFromPixels) result.source += "    const bool aps5_helper = simd_is_helper_thread();\n";
            if (pixelValidMask) result.source += "    uint aps5_valid = 1u;\n";
            if (inputInfo.pixel->psAlphaToCoverage) result.source += "    uint aps5_alpha_coverage = 0xffffffffu;\n    uint aps5_exported_coverage = 0xffffffffu;\n    aps5_out.coverage = 0xffffffffu;\n";
            if (inputInfo.pixel->QuadMasked()) result.source += QuadCoverage();
        } else if (meshStage) {
            meshEntry = MeshEntry();
            result.source += MslMeshSlots(target.argumentTable) + std::string(MslMeshPrelude()) + MslMeshInterface(meshLayout);
            result.source += "static void aps5_guest_mesh(" + Parameters(ParameterUse::GuestVertex) + ", constant aps5_mesh_slot* aps5_records, thread aps5_mesh_lane* aps5_mesh" + (ldsDwords != 0u ? ", threadgroup uint* aps5_lds" : "") + ")\n{\n";
        } else {
            result.source += "kernel void main0(";
            result.source += Parameters();
            result.source += ")\n{\n";
        }
        if (faults) {
            if (faultBuffer) result.source += "    device uint* const aps5_fault = APS5_BUFFER_0_" + Decimal(BindingNumber(RuntimeAbi::Binding::FaultBuffer)) + "(0);\n";
            result.source += "    bool aps5_stop = false;\n";
            if (masksWrites) result.source += "    bool aps5_faulted_h0 = false;\n    bool aps5_faulted_h1 = false;\n";
        }
        if (dma) {
            result.source += "    const aps5_bda aps5_b = {APS5_BUFFER_0_" + Decimal(BindingNumber(RuntimeAbi::Binding::BdaPagetable)) + "(0), uint(APS5_BUFFER_BYTES_0_" + Decimal(BindingNumber(RuntimeAbi::Binding::BdaPagetable)) + "(0) >> 2u), aps5_fault, " + Hex(static_cast<std::uint32_t>(program.Resources().stage)) + ", " + (program.Info().bdaWrites ? Spec(PipelineSpecialization::StorePages) : std::string("0u")) + "};\n";
        }
        if (splitState) result.source += SplitStateStart() + "    uint aps5_loop_visits = 0u;\n    uint aps5_loop_pc = 0u;\n";
        if (!meshStage) result.source += LdsDeclaration();
        if (scratch) {
            for (std::uint32_t lane = 0; lane < halves; ++lane) result.source += "    uint aps5_scratch_h" + Decimal(lane) + "[" + Decimal(program.Info().scratchDwords) + "];\n";
        }
        if (usesWindow) {
            for (std::uint32_t lane = 0; lane < halves; ++lane) result.source += "    uint aps5_window_h" + Decimal(lane) + "[" + Decimal(program.Metadata().vectorWindowSize) + "] = {};\n";
        }
        for (const auto& declaration : declarations) {
            result.source += "    ";
            result.source += declaration;
            result.source += '\n';
        }
        result.source += body;
        result.source += "}\n";
        if (result.expandsRectLists) result.source += RectListEntry();
        if (meshStage) result.source += meshEntry;
        return result;
    }

private:
    const IrProgram& program;
    const ShaderStageInputInfo& inputInfo;
    const CompiledBindingLayout& bindings;
    const ShaderTargetOptions& target;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
    std::string body;
    std::vector<std::string> declarations;
    std::set<std::string> declared;
    mutable std::unordered_map<const IrValue*, std::uint32_t> valueNumbers;
    std::uint32_t halves = 1;
    bool dma = false;
    bool masksWrites = false;
    bool faults = false;
    bool faultBuffer = false;
    bool writesSrtGuard = false;
    bool exportsPosition = false;
    bool inContinue = false;
    std::uint32_t half = 0;
    std::unordered_set<const IrValue*> uniformValues;
    std::array<std::uint32_t, 3> hostWorkgroup{1, 1, 1};
    std::map<std::uint32_t, std::size_t> blockIndexOfId;
    std::map<const IrBlock*, std::size_t> blockIndexOf;
    std::set<std::size_t> emittedBlocks;
    std::uint32_t indent = 1;
    struct LoopScope {
        std::uint32_t header;
        std::uint32_t merge;
        std::uint32_t continueBlock;
        std::string exitFlag;
        bool inContinue;
    };
    std::vector<LoopScope> loops;
    std::map<std::uint32_t, std::uint32_t> dispatchSpecs;
    ProgramRequirements requirements{};
    bool locksLds = false;
    bool atomicLocks = false;
    bool atomics64 = false;
    std::map<std::uint32_t, std::string> imageKinds;
    bool storesImages = false;
    bool atomicImages = false;
    bool wordAtomics = false;
    bool float64 = false;
    std::uint32_t ldsDwords = 0;
    bool privateLds = false;
    bool deviceLds = false;
    bool usesWindow = false;
    bool formatsBuffers = false;
    bool halfComponents = false;
    bool exactReciprocal = false;
    bool tables = false;
    bool interpolates = false;
    struct TableState {
        bool active = false;
        std::string element;
        std::string dword3;
        std::string sampler;
    } table;
    std::uint32_t sampleModes = 0;
    std::uint32_t mirrorCount = 0;
    std::map<std::uint32_t, std::uint32_t> usedBindings;
    std::map<std::uint32_t, std::set<std::uint32_t>> heapElements;
    bool usesPush = false;
    static constexpr std::uint32_t SplitLoopLimit = 1u << 12u;
    bool splitState = false;
    bool splitPairs = false;
    std::uint32_t loopLimit = 0;
    bool usesSet = false;
    bool usesGroup = false;
    bool usesLocal = false;
    bool usesIndex = false;
    bool usesGlobal = false;
    bool usesLane = false;
    bool usesOrigin = false;
    bool singleLaneHost = false;
    const char* waveLdsBarrier = nullptr;
    bool votesBranches = false;
    std::unordered_set<std::uint32_t> votedBlocks;
    bool flatLds = false;
    bool ldsParts = false;
    bool scratch = false;
    bool vertexStage = false;
    bool meshStage = false;
    MslMeshLayout meshLayout;
    bool pixelStage = false;
    std::map<std::uint32_t, std::string> pixelInputs;
    std::map<std::uint32_t, std::uint32_t> parameterSlots;
    std::map<std::uint32_t, std::uint32_t> colorOutputs;
    bool usesPosition = false;
    bool usesFrontFacing = false;
    bool usesBarycentric = false;
    bool usesLayerInput = false;
    std::vector<MslMergeTexture> mergeTextures;
    bool writesDepth = false;
    bool writesStencil = false;
    bool usesLinearBarycentric = false;
    bool readsHelper = false;
    bool pixelValidMask = false;
    bool writesFromPixels = false;
    bool readsCoverage = false;
    bool readsSampleId = false;
    bool readsSampleBarycentric = false;
    bool writesCoverage = false;
    std::set<std::uint32_t> preparedAttributes;
    bool usesVertexId = false;
    bool usesInstanceId = false;
    bool usesBaseInstance = false;
    struct VertexAttribute {
        std::uint32_t components = 1;
        IrTextureNumericClass numeric = IrTextureNumericClass::Float;
    };
    std::map<std::uint32_t, VertexAttribute> vertexAttributes;
    std::map<std::uint32_t, std::uint32_t> parameterOutputs;
    std::uint32_t clipDistances = 0;
    std::optional<std::uint32_t> depthRemapClip;
    std::optional<std::uint32_t> zeroPositionClip;
    MslTessellation::Layout tess;
    std::uint32_t barriersLeft = 0;
    bool ownerReturnsFirst = false;
    bool writesPointSize = false;
    bool writesLayer = false;
    bool writesViewport = false;

    static const char* StageName(IrShaderStage stage) {
        switch (stage) {
        case IrShaderStage::Compute: return "compute";
        case IrShaderStage::Vertex: return "vertex";
        case IrShaderStage::Pixel: return "pixel";
        case IrShaderStage::Local: return "local";
        case IrShaderStage::TessellationControl: return "tessellation control";
        case IrShaderStage::TessellationEvaluation: return "tessellation evaluation";
        case IrShaderStage::Mesh: return "mesh";
        default: return "other";
        }
    }

    const ShaderWorkgroupInputInfo* WorkgroupInfo() const {
        if (meshStage) return inputInfo.vertex != nullptr ? &inputInfo.vertex->mesh : nullptr;
        return inputInfo.compute;
    }

    void PrepareMesh() {
        if (inputInfo.vertex == nullptr) throw std::runtime_error("MSL emitter: mesh input info is missing");
        const auto& mesh = inputInfo.vertex->mesh;
        if (mesh.outputPrimitiveSize != 3u) throw MslNotYet("mesh program that does not draw triangles");
        if (mesh.capturedInput) throw MslNotYet("captured geometry input");
        if (program.Info().sharedMemoryBytes != 0u) throw MslNotYet("mesh program with LDS in device memory");
        meshLayout.vertexSlots = std::min(mesh.maxVertices, mesh.threadsNum[0]);
        meshLayout.primitiveSlots = std::min(mesh.maxPrimitives, mesh.threadsNum[0]);
        meshLayout.maxVertices = mesh.maxVertices;
        meshLayout.maxPrimitives = mesh.maxPrimitives;
        meshLayout.provokingVertex = mesh.provokingVertex;
        for (const auto& output : program.Info().outputs) {
            switch (output.kind) {
            case StageOutputKind::Position: exportsPosition = true; break;
            case StageOutputKind::Parameter:
                meshLayout.parameters.push_back(output.index);
                parameterOutputs.emplace(output.index, output.index);
                break;
            case StageOutputKind::Layer: writesLayer = true; break;
            default: throw MslNotYet("mesh output " + Decimal(static_cast<std::uint32_t>(output.kind)));
            }
        }
        meshLayout.layer = writesLayer;
        usesGroup = true;
        usesIndex = true;
    }

    std::string MeshArgument(const std::string& index) const {
        return "aps5_mesh_argument(aps5_records, " + index + ")";
    }

    std::string MeshDrawWord(std::uint32_t dword) {
        usesPush = true;
        return "aps5_push[" + Hex(MeshDrawPushOffsetBytes / 4u + dword) + "]";
    }

    std::string MeshEntry() {
        std::vector<std::string> lanes;
        for (half = 0; half < halves; ++half) lanes.push_back(Builtin(static_cast<std::uint32_t>(StageInputKind::LocalInvocationIndex), 0u));
        half = 0;
        const bool lds = ldsDwords != 0u;
        std::string text = "kernel void main0(" + Parameters() + ", constant aps5_mesh_slot* aps5_records [[buffer(2)]], uint3 aps5_groups [[threadgroups_per_grid]])\n{\n";
        text += LdsDeclaration();
        text += "    threadgroup uint2 aps5_mesh_allocation;\n";
        if (meshLayout.layer) text += "    threadgroup uint aps5_mesh_layers[" + Decimal(meshLayout.maxVertices) + "];\n";
        text += "    aps5_mesh_lane aps5_mesh[" + Decimal(halves) + "] = {};\n";
        for (std::uint32_t lane = 0; lane < halves; ++lane) text += "    aps5_mesh[" + Decimal(lane) + "].primitive = 0x80000000u;\n";
        text += "    aps5_guest_mesh(" + Parameters(ParameterUse::GuestCall) + ", aps5_records, aps5_mesh" + (lds ? ", aps5_lds" : "") + ");\n";
        return text + MslMeshRecords(meshLayout, lanes) + "}\n";
    }

    std::string LdsDeclaration() const {
        std::string text;
        if (privateLds) text += "    uint aps5_lds[" + Decimal(ldsDwords) + "];\n";
        else if (deviceLds) text += DeviceLdsStart();
        else if (ldsDwords != 0u) text += "    threadgroup uint aps5_lds[" + Decimal(ldsDwords + (requirements.ldsLock ? 1u : 0u)) + "];\n";
        if (locksLds) {
            text += "    if (aps5_index == 0u) atomic_store_explicit(" + LdsLock() + ", 0u, memory_order_relaxed);\n";
            text += LdsText("    threadgroup_barrier(mem_flags::mem_threadgroup);\n");
        }
        return text;
    }

    std::string ExportMember(const std::string& member) const {
        return (meshStage ? "aps5_mesh[" + Decimal(half) + "]." : std::string("aps5_out.")) + member;
    }

    void PrepareVertex() {
        if (inputInfo.vertex == nullptr) throw std::runtime_error("MSL emitter: vertex input info is missing");
        const auto& vertex = *inputInfo.vertex;
        for (const auto& input : program.Info().inputs) {
            if (input.kind != StageInputKind::Parameter) continue;
            VertexAttribute attribute;
            attribute.components = std::clamp(input.componentCount, 1u, 4u);
            if (input.location < static_cast<std::uint32_t>(ShaderVertexInputInfo::MaxResources) && input.location < static_cast<std::uint32_t>(vertex.resourcesNum)) {
                const auto numeric = VertexInputNumericClass(vertex.resources[input.location].Format());
                if (numeric == IrTextureNumericClass::Uint || numeric == IrTextureNumericClass::Sint) attribute.numeric = numeric;
            }
            const auto [found, inserted] = vertexAttributes.emplace(input.location, attribute);
            if (!inserted && (found->second.components != attribute.components || found->second.numeric != attribute.numeric)) throw std::runtime_error("MSL emitter: vertex inputs sharing attribute " + Decimal(input.location) + " disagree on their type");
        }
        bool position = false;
        for (const auto& output : program.Info().outputs) {
            switch (output.kind) {
            case StageOutputKind::Position: position = true; break;
            case StageOutputKind::Parameter: parameterOutputs.emplace(output.index, output.location); break;
            case StageOutputKind::PointSize: writesPointSize = true; break;
            case StageOutputKind::ClipDistance: clipDistances = std::max(clipDistances, output.index + 1u); break;
            case StageOutputKind::CullDistance: throw MslNotYet("cull distance");
            case StageOutputKind::Layer: writesLayer = true; break;
            case StageOutputKind::ViewportIndex: writesViewport = true; break;
            default: throw std::runtime_error("MSL emitter: a vertex program has a pixel output");
            }
        }
        exportsPosition = position;
        if (target.depthRangeRemap) {
            if (clipDistances > MaxClipDistances - 2u) throw std::runtime_error("MSL emitter: depth remap needs two free clip-distance components");
            depthRemapClip = clipDistances;
            clipDistances += 2u;
        }
        if (position && clipDistances < MaxClipDistances) {
            if (std::ranges::find(target.supportedCapabilities, DeviceFeature::ClipDistance) == target.supportedCapabilities.end()) throw std::runtime_error("MSL emitter: clipping a primitive with an all-zero clip position needs clip distances on the target device");
            zeroPositionClip = clipDistances;
            clipDistances += 1u;
        }
    }

    void CheckProgram() {
        const auto stage = program.Resources().stage;
        meshStage = stage == IrShaderStage::Mesh && target.meshAsCompute;
        const auto tessellationStage = MslTessellation::StageOf(stage);
        if (!meshStage && stage != IrShaderStage::Compute && stage != IrShaderStage::Vertex && stage != IrShaderStage::Pixel && tessellationStage == MslTessellation::Stage::None) throw MslNotYet(std::string(StageName(stage)) + " stage");
        if (tessellationStage != MslTessellation::Stage::None) {
            if (inputInfo.vertex == nullptr) throw std::runtime_error("MSL emitter: tessellation input info is missing");
            tess = MslTessellation::LayoutOf(program, inputInfo.vertex->tess);
            if (tess.stage == MslTessellation::Stage::Control) {
                if (const auto refusal = MslTessellation::BarrierRefusal(program)) throw MslNotYet(*refusal);
                barriersLeft = MslTessellation::BarrierCount(program);
                ownerReturnsFirst = barriersLeft == 0u;
                usesPush = true;
            }
        }
        vertexStage = stage == IrShaderStage::Vertex || tess.stage != MslTessellation::Stage::None;
        pixelStage = stage == IrShaderStage::Pixel;
        if (!program.Resources().srtPlanComplete || !program.Resources().resourceTrackingComplete || !program.Metadata().shaderInfoComplete || !program.Metadata().bindingLayoutComplete) throw std::runtime_error("MSL emitter requires a fully planned native shader program");
        ValidateProgram(program, true);
        requirements = AnalyzeProgramRequirements(program);
        faults = program.Info().usesDma || program.Info().usesFaultBuffer;
        faultBuffer = HasDescriptor(RuntimeAbi::Binding::FaultBuffer);
        if (faultBuffer) UseBinding(RuntimeAbi::Binding::FaultBuffer, 0u);
        if (program.Info().usesDma) {
            if (!HasDescriptor(RuntimeAbi::Binding::BdaPagetable) || !HasDescriptor(RuntimeAbi::Binding::FaultBuffer)) throw std::runtime_error("MSL emitter: BDA access without a page table and a fault buffer");
            if (target.bdaAbiVersion != BdaAbi::Version) throw std::runtime_error("MSL emitter: unsupported BDA ABI version");
            dma = true;
            UseBinding(RuntimeAbi::Binding::BdaPagetable, 0u);
            if (program.Info().bdaWrites) dispatchSpecs.emplace(PipelineSpecialization::StorePages, 0u);
        }
        if (vertexStage) {
            PrepareVertex();
            workgroup = {1u, 1u, 1u};
            singleLaneHost = target.subgroupSize == 1u || (target.subgroupStages & VertexSubgroupStage) == 0u;
        } else if (pixelStage) {
            PreparePixel();
            workgroup = {1u, 1u, 1u};
            singleLaneHost = target.subgroupSize == 1u || (target.subgroupStages & PixelSubgroupStage) == 0u;
        } else {
            const auto* compute = WorkgroupInfo();
            if (compute == nullptr) throw std::runtime_error("MSL emitter: compute input info is missing");
            workgroup = {compute->threadsNum[0] != 0u ? compute->threadsNum[0] : 1u, compute->threadsNum[1] != 0u ? compute->threadsNum[1] : 1u, compute->threadsNum[2] != 0u ? compute->threadsNum[2] : 1u};
            singleLaneHost = target.subgroupSize == 1u || target.subgroupStages == 0u;
            if (program.Metadata().splitState) PrepareSplitState();
            if (meshStage) PrepareMesh();
        }
        deviceLds = program.Info().sharedMemoryBytes != 0u;
        if (deviceLds) {
            if (stage != IrShaderStage::Compute) throw std::runtime_error("MSL emitter: device memory LDS outside a compute program");
            usesSet |= target.argumentTable;
            usesGroup = true;
        }
        const auto& order = program.BlockOrder();
        const auto& blocks = program.Metadata().blockInfo;
        if (order.size() != blocks.size()) throw std::runtime_error("MSL emitter: block order and block info disagree");
        hostWorkgroup = workgroup;
        waveLdsBarrier = WaveLdsBarrier(2u);
        if (!pixelStage && !singleLaneHost && program.WaveSize() == 64u && target.subgroupSize == 32u && (splitPairs || NeedsWholeWave())) {
            if (vertexStage) throw MslNotYet("wave64 cross-lane access in a vertex function");
            halves = 2;
            uniformValues = WaveUniformValues(program);
            const auto total = workgroup[0] * workgroup[1] * workgroup[2];
            hostWorkgroup = {(total + 63u) / 64u * 32u, 1u, 1u};
        }
        waveLdsBarrier = WaveLdsBarrier(halves);
        masksWrites = faults && (WaveOperations() || waveLdsBarrier != nullptr || GuestBarrier());
        for (std::size_t index = 0; index < order.size(); ++index) {
            const auto kind = blocks[index].terminator.kind;
            if (kind != TerminatorKind::Branch && kind != TerminatorKind::ConditionalBranch && kind != TerminatorKind::Return) throw MslNotYet("indirect or unsupported branch");
            blockIndexOfId[blocks[index].id] = index;
            blockIndexOf[order[index]] = index;
        }
        VoteBranches();
        CheckBarriers();
    }

    void VoteBranches() {
        const auto stage = program.Resources().stage;
        if ((stage != IrShaderStage::Compute && stage != IrShaderStage::Mesh) || singleLaneHost || (halves == 1u && program.WaveSize() > target.subgroupSize)) return;
        if (waveLdsBarrier == nullptr && !WaveOperations()) return;
        votesBranches = true;
        const BarrierFlow flow(program, BarrierScope::Subgroup, ScalarBranches::Voted);
        for (std::size_t index = 0; index < program.BlockOrder().size(); ++index) {
            if (flow.ConditionDiffers(*program.BlockOrder()[index])) votedBlocks.insert(program.Metadata().blockInfo[index].id);
        }
        if (!votedBlocks.empty()) NoteBarrierFlow(BarrierUse::Votes, program.Resources().shaderHash, false, {});
    }

    void CheckBarriers() const {
        if (program.Resources().stage != IrShaderStage::Compute && program.Resources().stage != IrShaderStage::Mesh) return;
        std::vector<const IrBlock*> rounds;
        std::vector<const IrBlock*> ordinary;
        std::vector<const IrBlock*> guest;
        for (const IrBlock* block : program.BlockOrder()) {
            const auto& instructions = block->Instructions();
            if (std::ranges::any_of(instructions, [&](const IrValue* value) { return SharedAccessOf(value->Opcode()) == SharedAccess::Atomic && Memory(*value).kind == ResourceKind::Lds && LaneOrderedShared(*value); })) rounds.push_back(block);
            if (waveLdsBarrier != nullptr && std::ranges::any_of(instructions, [](const IrValue* value) { return SharedAccessOf(value->Opcode()) != SharedAccess::None; })) ordinary.push_back(block);
            if (std::ranges::any_of(instructions, [](const IrValue* value) { return value->Opcode() == IrOpcode::Barrier; })) guest.push_back(block);
        }
        const bool oneSubgroup = hostWorkgroup[0] * hostWorkgroup[1] * hostWorkgroup[2] <= target.subgroupSize;
        const auto groupScope = oneSubgroup ? BarrierScope::Subgroup : BarrierScope::Workgroup;
        const bool wholeGroup = waveLdsBarrier != nullptr && std::string_view(waveLdsBarrier).starts_with("threadgroup_barrier");
        const auto waveScope = wholeGroup ? groupScope : BarrierScope::Subgroup;
        const auto reasonOf = [&](const std::vector<const IrBlock*>& blocks, BarrierScope scope) {
            std::string reason;
            if (blocks.empty()) return reason;
            const BarrierFlow flow(program, scope, votesBranches ? ScalarBranches::Voted : ScalarBranches::PerLane);
            for (const IrBlock* block : blocks) {
                if (const auto found = flow.Divergent(*block)) return *found;
            }
            return reason;
        };
        const auto hash = program.Resources().shaderHash;
        if (!ordinary.empty()) NoteBarrierFlow(BarrierUse::WaveLds, hash, waveScope == BarrierScope::Workgroup, reasonOf(ordinary, waveScope));
        if (!guest.empty()) NoteBarrierFlow(BarrierUse::Guest, hash, groupScope == BarrierScope::Workgroup, reasonOf(guest, groupScope));
        if (ordinary.empty() && guest.empty()) NoteBarrierFlow(BarrierUse::None, hash, false, {});
        if (rounds.empty() || (halves == 1u && program.WaveSize() > target.subgroupSize)) return;
        if (waveLdsBarrier == nullptr) throw MslNotYet("lane-ordered LDS atomic without a barrier for its wave");
        if (waveScope == BarrierScope::Workgroup) throw MslNotYet("lane-ordered LDS atomic rounds over more than one subgroup");
        const auto reason = reasonOf(rounds, waveScope);
        NoteBarrierFlow(BarrierUse::Rounds, hash, false, reason);
        if (!reason.empty()) throw MslNotYet("lane-ordered LDS atomic rounds: " + reason);
    }

    bool Shared(const IrValue& value) const {
        return halves == 1u || (uniformValues.contains(&value) && value.Type() != IrType::Void && !IrOpcodeHasSideEffects(value.Opcode()));
    }

    std::uint32_t Number(const IrValue& value) const {
        return valueNumbers.try_emplace(&value, static_cast<std::uint32_t>(valueNumbers.size())).first->second;
    }

    std::string HalfName(const IrValue& value, std::uint32_t which) const {
        const auto base = "v" + Decimal(Number(value));
        return Shared(value) ? base : base + "_h" + Decimal(which);
    }

    bool HasDescriptor(RuntimeAbi::Binding kind) const {
        const auto& descriptors = program.Metadata().bindings.descriptors;
        return std::any_of(descriptors.begin(), descriptors.end(), [&](const auto& descriptor) { return descriptor.kind == kind; });
    }

    void PrepareSplitState() {
        if (!faults || !faultBuffer) throw std::runtime_error("MSL emitter: a split state program without a fault buffer");
        splitState = true;
        usesSet |= target.argumentTable;
        usesGroup = true;
        usesOrigin = true;
        loopLimit = SplitLoopLimit;
        if (const char* given = std::getenv("APS5_LOOP_GUARD"); given != nullptr) {
            if (const auto limit = static_cast<std::uint32_t>(std::strtoul(given, nullptr, 0)); limit != 0u) loopLimit = limit;
        }
        splitPairs = !singleLaneHost && program.WaveSize() == 64u && target.subgroupSize == 32u;
    }

    std::string SplitStateStart() const {
        using namespace SplitStateAbi;
        const auto word = [](std::uint32_t index) { return "aps5_split[" + Decimal(index) + "u]"; };
        std::string text = "    device uint* const aps5_split = " + (target.argumentTable ? HeadSlot(ArgumentTableAbi::Head::SplitState) : std::string("aps5_set3.state")) + ";\n";
        text += "    const uint aps5_split_launched = aps5_group.x + aps5_origin.x;\n";
        text += "    const uint aps5_split_group = " + word(GroupListDword) + " != 0u ? aps5_split[" + word(GroupListOffsetDword) + " + aps5_split_launched] : aps5_split_launched;\n";
        text += "    const uint aps5_split_linear = " + word(GroupBaseDword) + " + aps5_split_group;\n";
        text += "    if (aps5_split_linear >= " + word(GroupCountDword) + " * " + word(GroupCountDword + 1u) + " * " + word(GroupCountDword + 2u) + ") return;\n";
        return text;
    }

    std::string SplitGroup(std::uint32_t component) const {
        const auto count = [](std::uint32_t axis) { return "aps5_split[" + Decimal(SplitStateAbi::GroupCountDword + axis) + "u]"; };
        std::string divided = "aps5_split_linear";
        for (std::uint32_t axis = 0; axis < component; ++axis) divided = "(" + divided + " / " + count(axis) + ")";
        return component == 2u ? divided : "(" + divided + " % " + count(component) + ")";
    }

    std::string SplitWord(const IrValue& instruction) {
        if (!splitState) throw std::runtime_error("MSL emitter: split state is accessed in a program that has no split state buffer");
        usesIndex = true;
        const auto threads = splitPairs ? hostWorkgroup[0] * hostWorkgroup[1] * hostWorkgroup[2] : workgroup[0] * workgroup[1] * workgroup[2];
        const auto index = splitPairs ? std::string("aps5_index") : Builtin(static_cast<std::uint32_t>(StageInputKind::LocalInvocationIndex), 0u);
        auto lane = "aps5_split_group * " + Decimal(threads) + "u + " + index;
        if (splitPairs) lane = "(" + lane + ") * 2u + " + Decimal(half) + "u";
        return "aps5_split[" + Arg(instruction, 0) + " * aps5_split[" + Decimal(SplitStateAbi::CapacityDword) + "u] + " + lane + " + " + Decimal(SplitStateAbi::HeaderDwords) + "u]";
    }

    void FaultWords(const std::string& condition, const std::string& low, const std::string& high, const std::string& bytes, const std::string& pc, BdaAbi::FaultReason reason) {
        const auto call = "aps5_bda_fault(" + FaultState() + ", " + Decimal(static_cast<std::uint32_t>(reason)) + "u, ulong(" + low + ") | (ulong(" + high + ") << 32u), " + bytes + ", " + pc + ");";
        Line(condition.empty() ? call : "if (" + condition + ") " + call);
    }

    bool LoopMerge(std::uint32_t id) const {
        return std::ranges::any_of(program.Metadata().blockInfo, [&](const auto& info) { return info.terminator.loopHeader && info.terminator.mergeBlock == id; });
    }

    std::string LimitLoopExit(const BlockInfo& info, const std::string& condition) {
        const auto& term = info.terminator;
        if (loopLimit == 0u) return condition;
        const bool leavesWhenTrue = LoopMerge(term.trueBlock);
        if (!leavesWhenTrue && !LoopMerge(term.falseBlock)) return condition;
        const auto tripped = "aps5_tripped" + Decimal(info.id);
        Line("aps5_loop_visits += 1u;");
        Line("const bool " + tripped + " = aps5_loop_visits > " + Decimal(loopLimit) + "u;");
        Line("if (" + tripped + " && aps5_loop_pc == 0u) aps5_loop_pc = " + Hex(info.startPc + 1u) + ";");
        return leavesWhenTrue ? "(" + condition + ") || " + tripped : "(" + condition + ") && !" + tripped;
    }

    void ReportLoopLimit() {
        if (loopLimit == 0u) return;
        const auto hash = program.Resources().shaderHash;
        FaultWords("aps5_loop_pc != 0u", Hex(static_cast<std::uint32_t>(hash)), Hex(static_cast<std::uint32_t>(hash >> 32u)), Decimal(loopLimit) + "u", "aps5_loop_pc - 1u", BdaAbi::FaultReason::LoopLimit);
    }

    bool GuestBarrier() const {
        if (program.Resources().stage != IrShaderStage::Compute && program.Resources().stage != IrShaderStage::Mesh) return false;
        return std::ranges::any_of(program.BlockOrder(), [](const IrBlock* block) { return std::ranges::any_of(block->Instructions(), [](const IrValue* value) { return value->Opcode() == IrOpcode::Barrier; }); });
    }

    bool WaveOperations() const {
        if (halves == 2u) return true;
        return NeedsWholeWave();
    }

    bool NeedsWholeWave() const {
        const auto& blocks = program.Metadata().blockInfo;
        for (const auto& info : blocks) {
            if (info.terminator.kind == TerminatorKind::ConditionalBranch && info.terminator.trueBlock != info.terminator.falseBlock && IsWaveMaskBranch(info.terminator.condition)) return true;
        }
        for (const IrBlock* block : program.BlockOrder()) {
            for (const IrValue* instruction : block->Instructions()) {
                if (LaneOrderedShared(*instruction)) return true;
                switch (instruction->Opcode()) {
                case IrOpcode::Ballot:
                case IrOpcode::ReadFirstLane:
                case IrOpcode::ReadLane:
                case IrOpcode::WriteLane:
                case IrOpcode::DppMoveU32:
                case IrOpcode::DppUpdateU32:
                case IrOpcode::Permlane16U32:
                case IrOpcode::SwizzleU32:
                case IrOpcode::BpermuteU32:
                case IrOpcode::PermuteU32:
                case IrOpcode::DataAppend:
                case IrOpcode::DataConsume:
                case IrOpcode::DataOrderedCount:
                case IrOpcode::DataOrderedSwap:
                case IrOpcode::HalfSwapU32: return true;
                default: break;
                }
            }
        }
        return false;
    }

    std::string Name(const IrValue& value) const {
        return HalfName(value, half);
    }

    std::string HalfArg(const IrValue& instruction, std::size_t index, std::uint32_t which) const {
        const IrValue* argument = instruction.Argument(index)->Resolve();
        if (argument->HasImmediate()) return Literal(*argument);
        if (argument->Opcode() == IrOpcode::Void) throw MslNotYet("operand without a value");
        return HalfName(*argument, which);
    }

    std::string Literal(const IrValue& value) const {
        switch (value.Type()) {
        case IrType::U1: return value.ImmediateBool() ? "true" : "false";
        case IrType::U8: return Hex(value.ImmediateU8());
        case IrType::U16: return Hex(value.ImmediateU16());
        case IrType::F16: return Hex(value.ImmediateF16Bits());
        case IrType::U32:
        case IrType::S32: return Hex(value.ImmediateU32());
        case IrType::F32: return "as_type<float>(" + Hex(std::bit_cast<std::uint32_t>(value.ImmediateF32())) + ")";
        case IrType::U64: {
            const auto bits = value.ImmediateU64();
            return "uint2(" + Hex(static_cast<std::uint32_t>(bits)) + ", " + Hex(static_cast<std::uint32_t>(bits >> 32u)) + ")";
        }
        default: throw MslNotYet("immediate of type " + Decimal(static_cast<std::uint32_t>(value.Type())));
        }
    }

    std::string Arg(const IrValue& instruction, std::size_t index) const {
        const IrValue* argument = instruction.Argument(index)->Resolve();
        if (argument->HasImmediate()) return Literal(*argument);
        if (argument->Opcode() == IrOpcode::Void) throw MslNotYet("operand without a value");
        return Name(*argument);
    }

    const MemoryInfo& Memory(const IrValue& instruction) const {
        const auto index = instruction.Flags<MemoryFlags>().index;
        const auto& infos = program.Resources().memoryInfo;
        if (index >= infos.size()) throw std::runtime_error("MSL emitter: memory info index out of range");
        return infos[index];
    }

    void Line(const std::string& text) {
        body.append(indent * 4u, ' ');
        body += text;
        body += '\n';
    }

    std::string Declare(const IrValue& value) {
        if (declared.insert(Name(value)).second) declarations.push_back(TypeName(value.Type()) + " " + Name(value) + ";");
        return Name(value);
    }

    void Define(const IrValue& instruction, const std::string& expression) {
        Line(Declare(instruction) + " = " + expression + ";");
    }

    std::size_t BlockIndex(std::uint32_t id) const {
        const auto found = blockIndexOfId.find(id);
        if (found == blockIndexOfId.end()) throw std::runtime_error("MSL emitter: branch to an unknown block " + Decimal(id));
        return found->second;
    }

    void EmitEdge(std::size_t from, std::uint32_t toId) {
        for (half = 0; half < halves; ++half) EmitEdgeHalf(from, toId);
        half = 0;
    }

    void EmitEdgeHalf(std::size_t from, std::uint32_t toId) {
        const IrBlock* source = program.BlockOrder()[from];
        const IrBlock* target = program.BlockOrder()[BlockIndex(toId)];
        std::vector<std::pair<const IrValue*, std::string>> copies;
        for (const IrValue* instruction : target->Instructions()) {
            if (instruction->Opcode() != IrOpcode::Phi) continue;
            if (half != 0u && Shared(*instruction)) continue;
            bool found = false;
            for (std::size_t operand = 0; operand < instruction->PhiBlockCount(); ++operand) {
                if (instruction->PhiBlock(operand) != source) continue;
                copies.emplace_back(instruction, Arg(*instruction, operand));
                found = true;
                break;
            }
            if (!found) throw std::runtime_error("MSL emitter: a phi of block " + Decimal(toId) + " has no operand for one of its predecessors");
        }
        if (copies.empty()) return;
        if (copies.size() == 1u) {
            Line(Declare(*copies.front().first) + " = " + copies.front().second + ";");
            return;
        }
        const auto temporary = [&](std::size_t copy) { return "p" + Name(*copies[copy].first) + "_" + Decimal(static_cast<std::uint32_t>(from)); };
        for (std::size_t copy = 0; copy < copies.size(); ++copy) Line("const " + TypeName(copies[copy].first->Type()) + " " + temporary(copy) + " = " + copies[copy].second + ";");
        for (std::size_t copy = 0; copy < copies.size(); ++copy) Line(Declare(*copies[copy].first) + " = " + temporary(copy) + ";");
    }

    std::string BranchTest(const BlockInfo& info) {
        if (info.condition == nullptr) throw std::runtime_error("MSL emitter: a conditional branch without a condition");
        const IrValue* resolved = info.condition->Resolve();
        const auto value = [&](std::uint32_t which) { return resolved->HasImmediate() ? Literal(*resolved) : HalfName(*resolved, which); };
        if (votedBlocks.contains(info.id)) {
            const bool zero = info.terminator.condition == ShaderRecompiler::BranchCondition::SccZero;
            const auto lane = [&](std::uint32_t which) { return (zero ? "!" : "") + value(which); };
            return std::string(zero ? "!" : "") + "simd_any(" + lane(0u) + (halves == 2u && value(1u) != value(0u) ? " || " + lane(1u) : "") + ")";
        }
        if (!IsWaveMaskBranch(info.terminator.condition)) return value(0u);
        const auto kind = info.terminator.condition;
        const bool nonZero = kind == ShaderRecompiler::BranchCondition::ExecNonZero || kind == ShaderRecompiler::BranchCondition::VccNonZero;
        if (halves == 2u) {
            if (nonZero) return "simd_any(" + value(0u) + " || " + value(1u) + ")";
            return "!simd_any(!" + value(0u) + " || !" + value(1u) + ")";
        }
        if (nonZero) return WaveAny(value(0u));
        return "!" + WaveAny("!" + value(0u));
    }

    std::string WaveAny(const std::string& predicate) {
        if (singleLaneHost) return "(" + predicate + ")";
        if (!pixelStage && program.WaveSize() > target.subgroupSize) throw MslNotYet("wave64 vote on a 32-lane host subgroup");
        return "simd_any(" + predicate + ")";
    }

    bool IsContinueTarget(std::uint32_t id) const {
        for (const auto& info : program.Metadata().blockInfo) {
            if (info.terminator.loopHeader && info.terminator.continueBlock == id) return true;
        }
        return false;
    }

    void EmitBlockInstructions(std::size_t index) {
        if (!emittedBlocks.insert(index).second) throw MslNotYet("a block reached outside its construct");
        inContinue = IsContinueTarget(program.Metadata().blockInfo[index].id);
        bool ldsWritten = true;
        bool ldsRead = false;
        for (const IrValue* instruction : program.BlockOrder()[index]->Instructions()) {
            if (instruction->Opcode() == IrOpcode::Phi) continue;
            if (waveLdsBarrier != nullptr) {
                const auto access = SharedAccessOf(instruction->Opcode());
                if (instruction->Opcode() == IrOpcode::Barrier) {
                    ldsWritten = false;
                    ldsRead = false;
                } else if (access != SharedAccess::None) {
                    const bool writes = access != SharedAccess::Read;
                    if (ldsWritten || (writes && ldsRead)) {
                        Line(LdsText(waveLdsBarrier));
                        ldsWritten = false;
                        ldsRead = false;
                    }
                    ldsWritten |= writes;
                    ldsRead |= access != SharedAccess::Write;
                }
            }
            if (Shared(*instruction)) {
                EmitGuarded(*instruction);
                continue;
            }
            for (half = 0; half < halves; ++half) EmitGuarded(*instruction);
            half = 0;
        }
    }

    void EmitLoop(std::size_t index) {
        const auto& info = program.Metadata().blockInfo[index];
        const auto& term = info.terminator;
        if (term.mergeBlock == InvalidControlFlowId || term.continueBlock == InvalidControlFlowId) throw MslNotYet("a loop without a merge or continue block");
        const auto flag = "aps5_exit" + Decimal(info.id);
        Line("bool " + flag + " = false;");
        Line("for (;;) {");
        ++indent;
        loops.push_back({info.id, term.mergeBlock, term.continueBlock, flag, false});
        Line("do {");
        ++indent;
        EmitRegion(index, InvalidControlFlowId, true);
        --indent;
        Line("} while (false);");
        Line("if (" + flag + ") break;");
        loops.back().inContinue = true;
        if (term.continueBlock != info.id) EmitRegion(BlockIndex(term.continueBlock), InvalidControlFlowId, false);
        loops.pop_back();
        --indent;
        Line("}");
    }

    void EmitRegion(std::size_t index, std::uint32_t end, bool loopEntry) {
        const auto& infos = program.Metadata().blockInfo;
        bool first = loopEntry;
        for (;;) {
            const auto& info = infos[index];
            if (!first) {
                if (info.id == end) return;
                if (!loops.empty()) {
                    const auto& loop = loops.back();
                    if (info.id == loop.merge) {
                        if (!loop.inContinue) Line(loop.exitFlag + " = true;");
                        Line("break;");
                        return;
                    }
                    if (!loop.inContinue && info.id == loop.continueBlock) {
                        Line("break;");
                        return;
                    }
                    if (loop.inContinue && info.id == loop.header) {
                        Line("continue;");
                        return;
                    }
                }
                if (info.terminator.loopHeader) {
                    EmitLoop(index);
                    index = BlockIndex(info.terminator.mergeBlock);
                    continue;
                }
            }
            first = false;
            EmitBlockInstructions(index);
            const auto& term = info.terminator;
            if (term.kind == TerminatorKind::Return) {
                ReportLoopLimit();
                Line(std::string(StageReturn()) + ";");
                return;
            }
            if (term.kind == TerminatorKind::Branch || term.trueBlock == term.falseBlock) {
                EmitEdge(index, term.trueBlock);
                index = BlockIndex(term.trueBlock);
                continue;
            }
            const auto condition = LimitLoopExit(info, BranchTest(info));
            const bool selection = !term.loopHeader && term.mergeBlock != InvalidControlFlowId;
            const auto arms = selection ? term.mergeBlock : end;
            Line("if (" + condition + ") {");
            ++indent;
            EmitEdge(index, term.trueBlock);
            EmitRegion(BlockIndex(term.trueBlock), arms, false);
            --indent;
            Line("} else {");
            ++indent;
            EmitEdge(index, term.falseBlock);
            EmitRegion(BlockIndex(term.falseBlock), arms, false);
            --indent;
            Line("}");
            if (!selection) return;
            index = BlockIndex(term.mergeBlock);
        }
    }

    std::string Exact(const std::string& helper, const std::string& left, const std::string& right, const char* plain) const {
        if (target.contractFloat) return "(" + left + " " + plain + " " + right + ")";
        return helper + "(" + left + ", " + right + ")";
    }

    std::string FAdd(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(1.0f, " + left + ", " + right + ")";
        return Exact("spvFAdd", left, right, "+");
    }

    std::string FSub(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(-1.0f, " + right + ", " + left + ")";
        return Exact("spvFSub", left, right, "-");
    }

    std::string ExactSubF(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(-1.0f, " + right + ", " + left + ")";
        return "spvFSub(" + left + ", " + right + ")";
    }

    std::string ExactMulF(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(" + left + ", " + right + ", -0.0f)";
        return "spvFMul(" + left + ", " + right + ")";
    }

    std::string TurnSeries(const std::string& name, const std::string& turns, bool sine) {
        Line("const float " + name + "_q = " + ExactMulF(turns, turns) + ";");
        const std::vector<std::uint32_t> coefficients = sine ? std::vector<std::uint32_t>{0xc17183a8u, 0x42283c1au, 0xc2996966u, 0x42a335e3u, 0xc2255de7u, 0x40c90fdbu} : std::vector<std::uint32_t>{0x40fce9c5u, 0xc1d368f9u, 0x4270fa83u, 0xc2aae9e4u, 0x4281e0f8u, 0xc19de9e6u, 0x3f800000u};
        Line("float " + name + "_p = as_type<float>(" + Hex(coefficients[0]) + ");");
        for (std::size_t index = 1; index < coefficients.size(); ++index) Line(name + "_p = fma(" + name + "_p, " + name + "_q, as_type<float>(" + Hex(coefficients[index]) + "));");
        return sine ? ExactMulF(turns, name + "_p") : name + "_p";
    }

    void Log2(const IrValue& instruction) {
        const auto name = Name(instruction);
        const auto source = Arg(instruction, 0);
        Line("const float " + name + "_v = log2(" + source + ");");
        Line("const float " + name + "_d = " + ExactSubF(source, "1.0f") + ";");
        Line(Declare(instruction) + " = " + name + "_v;");
        Line("if (abs(" + name + "_d) <= 0.125f) {");
        ++indent;
        Line("float " + name + "_p = -0.125f;");
        for (const std::uint32_t coefficient : {0x3e124925u, 0xbe2aaaabu, 0x3e4ccccdu, 0xbe800000u, 0x3eaaaaabu, 0xbf000000u, 0x3f800000u}) Line(name + "_p = fma(" + name + "_p, " + name + "_d, as_type<float>(" + Hex(coefficient) + "));");
        Line("const float " + name + "_s = " + ExactMulF(ExactMulF(name + "_d", name + "_p"), "as_type<float>(0x3fb8aa3bu)") + ";");
        Line("if ((as_type<uint>(" + name + "_v) - as_type<uint>(" + name + "_s) + 4u) > 8u) " + name + " = " + name + "_s;");
        --indent;
        Line("}");
    }

    void Trig(const IrValue& instruction, bool sine) {
        const auto name = Name(instruction);
        const auto source = Arg(instruction, 0);
        Line("float " + name + "_y = " + source + " - rint(" + source + ");");
        if (sine) Line("if ((as_type<uint>(" + source + ") & 0x7fffffffu) == 0u) " + name + "_y = " + source + ";");
        Line("const float " + name + "_a = abs(" + name + "_y);");
        std::string distance;
        std::string series;
        std::string linearConstant;
        std::string linearLimit;
        if (sine) {
            Line("const bool " + name + "_h = " + name + "_a > 0.25f;");
            Line("const float " + name + "_d = " + name + "_h ? " + ExactSubF("0.5f", name + "_a") + " : " + name + "_a;");
            distance = name + "_d";
            const auto cosine = TurnSeries(name + "_c", ExactSubF("0.25f", distance), false);
            const auto sineSeries = TurnSeries(name + "_s", distance, true);
            Line("const float " + name + "_r = " + distance + " > 0.125f ? " + cosine + " : " + sineSeries + ";");
            series = name + "_r";
            Line("const float " + name + "_v = sin(" + name + "_a * 6.28318548202514648438f);");
            linearConstant = name + "_h ? as_type<float>(0x40c90fdbu) : as_type<float>(0x40c90fd5u)";
            linearLimit = name + "_h ? 0x39800000u : 0x39c00000u";
        } else {
            Line("const float " + name + "_d = " + ExactSubF("0.25f", name + "_a") + ";");
            distance = name + "_d";
            Line("const bool " + name + "_e = " + name + "_a > 0.125f;");
            Line("const bool " + name + "_t = " + name + "_a > 0.375f;");
            const auto middle = TurnSeries(name + "_s", distance, true);
            const auto low = TurnSeries(name + "_c", name + "_t ? " + ExactSubF("0.5f", name + "_a") + " : " + name + "_a", false);
            Line("const float " + name + "_r = (" + name + "_e && !" + name + "_t) ? " + middle + " : (" + name + "_t ? -" + low + " : " + low + ");");
            series = name + "_r";
            Line("const float " + name + "_v = cos(" + name + "_a * 6.28318548202514648438f);");
            linearConstant = "as_type<float>(0x40c90fdbu)";
            linearLimit = "0x39800000u";
        }
        Line("const float " + name + "_f = (as_type<uint>(" + name + "_v) - as_type<uint>(" + series + ") + 4u) > 8u ? " + series + " : " + name + "_v;");
        Line("const float " + name + "_n = (as_type<uint>(" + distance + ") & 0x7fffffffu) < (" + linearLimit + ") ? " + distance + " * (" + linearConstant + ") : " + name + "_f;");
        if (sine) {
            Line("const float " + name + "_g = as_type<float>(as_type<uint>(" + name + "_n) | (as_type<uint>(" + name + "_y) & 0x80000000u));");
            Line(Declare(instruction) + " = " + name + "_a == 0.5f ? 0.0f : " + name + "_g;");
        } else {
            Line(Declare(instruction) + " = " + name + "_n;");
        }
    }

    std::string FMul(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(" + left + ", " + right + ", -0.0f)";
        return Exact("spvFMul", left, right, "*");
    }

    std::string Binary(const IrValue& instruction, const char* op) const {
        return "(" + Arg(instruction, 0) + " " + op + " " + Arg(instruction, 1) + ")";
    }

    std::string Signed(const std::string& value) const {
        return "as_type<int>(" + value + ")";
    }

    std::string Unsigned(const std::string& value) const {
        return "as_type<uint>(" + value + ")";
    }

    std::string MinMax(const std::string& left, const std::string& right, bool isSigned, bool maximum) const {
        const auto condition = isSigned ? "(" + Signed(left) + (maximum ? " > " : " < ") + Signed(right) + ")" : "(" + left + (maximum ? " > " : " < ") + right + ")";
        return "(" + condition + " ? " + left + " : " + right + ")";
    }

    std::string FMinMax(const IrValue& instruction, std::size_t left, std::size_t right, bool maximum) const {
        const IrValue* lhs = instruction.Argument(left)->Resolve();
        if (maximum && lhs->HasImmediate() && lhs->Type() == IrType::F32 && std::bit_cast<std::uint32_t>(lhs->ImmediateF32()) == 0u) {
            const auto rhs = Arg(instruction, right);
            return "((" + rhs + " > " + Literal(*lhs) + ") ? " + rhs + " : " + Literal(*lhs) + ")";
        }
        return "aps5_fminmax(" + Arg(instruction, left) + ", " + Arg(instruction, right) + ", " + (maximum ? "true" : "false") + ")";
    }

    std::string RuntimeImageKindFlag(std::uint32_t resource, std::uint32_t flag) {
        const auto& bindings = program.Metadata().bindings;
        const auto slot = bindings.ImageKindSlot(resource);
        if (!slot.has_value()) throw std::runtime_error("MSL emitter: an image kind is absent from the shader data");
        const auto word = ShaderDataDword(bindings.ImageKindDword() + *slot / RuntimeAbi::ImageKindsPerDword);
        return "((" + word + " & " + Hex(flag << (*slot % RuntimeAbi::ImageKindsPerDword * RuntimeAbi::ImageKindBits)) + ") != 0u)";
    }

    std::string ShaderDataDword(std::uint32_t dword) {
        const IrBindingLayout& layout = program.Metadata().bindings;
        if (layout.UsesPushData()) {
            usesPush = true;
            return "aps5_push[" + Spec(PipelineSpecialization::PushDataOffset) + " + " + Hex(dword) + "]";
        }
        return "APS5_BUFFER_0_" + UseBinding(RuntimeAbi::Binding::ShaderData, 0) + "(0)[" + Hex(dword) + "]";
    }

    std::uint32_t BindingNumber(RuntimeAbi::Binding kind) const {
        return NativeBinding(program.Resources().stage, kind);
    }

    std::string ElementPlace(RuntimeAbi::Binding kind, std::uint32_t element) {
        if (target.argumentTable) return Decimal(element) + "u";
        const auto index = PipelineSpecialization::DescriptorIndex(static_cast<std::uint32_t>(kind), element);
        dispatchSpecs.emplace(index, element);
        heapElements[BindingNumber(kind)].insert(index);
        return Spec(index);
    }

    static std::string HeadSlot(ArgumentTableAbi::Head head) {
        return "aps5_set0.slot[" + Decimal(ArgumentTableAbi::HeadOffset(head) / ArgumentTableAbi::SlotBytes) + "u]";
    }

    static RuntimeAbi::Binding KindOf(std::uint32_t number) {
        if (number == RuntimeAbi::ImageStorageTableBinding) return RuntimeAbi::Binding::ImageStorageTable;
        if (number == RuntimeAbi::ImageTableBinding) return RuntimeAbi::Binding::ImageTable;
        return static_cast<RuntimeAbi::Binding>(number % static_cast<std::uint32_t>(RuntimeAbi::Binding::Count));
    }

    std::string TableDefinitions() const {
        const auto layout = ArgumentTableLayoutFor(program.Metadata().bindings, program.Resources().stage);
        std::string text;
        for (const auto& [number, last] : usedBindings) {
            const auto suffix = "0_" + Decimal(number);
            const auto slot = "APS5_SLOT_" + suffix;
            const auto head = ArgumentTableAbi::HeadOf(KindOf(number));
            const auto range = std::ranges::find(layout.kinds, number, &ArgumentTableAbi::KindRange::binding);
            if (!head && (range == layout.kinds.end() || last >= range->count)) throw std::runtime_error("MSL emitter: an element lies outside of its argument table");
            const auto offset = head ? ArgumentTableAbi::HeadOffset(*head) : range->offset;
            text += "#define " + slot + " " + Decimal(offset / ArgumentTableAbi::SlotBytes) + "u\n";
            text += "#define APS5_BUFFER_" + suffix + "(element) (aps5_set0.slot[" + slot + " + (element) * 2u])\n";
            text += "#define APS5_BUFFER_BYTES_" + suffix + "(element) (reinterpret_cast<constant uint*>(&aps5_set0.slot[" + slot + " + (element) * 2u + 1u])[0])\n";
            text += "#define APS5_IMAGE_" + suffix + "(element) (reinterpret_cast<constant aps5_image_" + suffix + "*>(&aps5_set0.slot[" + slot + " + (element)])->t)\n";
            text += "#define APS5_TABLE_" + suffix + "(type, element) (reinterpret_cast<device const type*>(aps5_set0.slot[" + slot + "])[(element)].t)\n";
        }
        for (const auto& [number, type] : imageKinds) text += "struct aps5_image_0_" + Decimal(number) + " {\n    " + type + " t [[id(0)]];\n};\n";
        text += "struct aps5_set0_slots {\n    device uint* slot [[id(0)]] [" + Decimal(layout.bytes / ArgumentTableAbi::SlotBytes) + "];\n};\n";
        return text + "\n";
    }

    std::string UseBinding(RuntimeAbi::Binding kind, std::uint32_t element) {
        usesSet = true;
        const auto number = BindingNumber(kind);
        auto& last = usedBindings[number];
        last = std::max(last, element);
        return Decimal(number);
    }

    void CrossLane() {
        if (pixelStage) {
            if (singleLaneHost) throw MslNotYet("cross-lane access in a pixel function on a one-lane host");
            if (target.subgroupSize != 32u) throw MslNotYet("cross-lane access in a pixel function on a host subgroup other than 32 lanes");
            return;
        }
        if (singleLaneHost) return;
        if (halves == 2u) return;
        if (program.WaveSize() > target.subgroupSize) throw MslNotYet("wave64 cross-lane access on a 32-lane host subgroup");
        if (program.WaveSize() != target.subgroupSize) throw MslNotYet("cross-lane access on a host subgroup wider than the wave");
    }

    std::pair<std::string, std::string> DppTarget(std::uint32_t control, const std::string& lane) const {
        const auto group = [&](std::uint32_t perm, std::uint32_t bits) {
            const std::uint32_t mask = (1u << bits) - 1u;
            return std::pair<std::string, std::string>{"((" + lane + " & " + Hex(~mask) + ") | ((" + Hex(perm) + " >> ((" + lane + " & " + Hex(mask) + ") * " + Decimal(bits) + "u)) & " + Hex(mask) + "))", "true"};
        };
        const auto row = "(" + lane + " & 0xfffffff0u)";
        const auto inRow = "(" + lane + " & 0xfu)";
        if ((control & DppMoveFlags::Lanes8) != 0u) return group(control & ~DppMoveFlags::Lanes8, 3u);
        if (control <= 0xffu) return group(control, 2u);
        if (control >= 0x101u && control <= 0x10fu) {
            const auto amount = control & 0xfu;
            return {"(" + row + " | (" + inRow + " + " + Hex(amount) + "))", "(" + inRow + " < " + Hex(16u - amount) + ")"};
        }
        if (control >= 0x111u && control <= 0x11fu) {
            const auto amount = control & 0xfu;
            return {"(" + row + " | (" + inRow + " - " + Hex(amount) + "))", "(" + inRow + " >= " + Hex(amount) + ")"};
        }
        if (control >= 0x121u && control <= 0x12fu) {
            const auto amount = control & 0xfu;
            return {"(" + row + " | (" + inRow + " >= " + Hex(amount) + " ? " + inRow + " - " + Hex(amount) + " : " + inRow + " + " + Hex(16u - amount) + "))", "true"};
        }
        if (control == 0x140u) return {"(" + row + " | (0xfu - " + inRow + "))", "true"};
        if (control == 0x141u) return {"((" + lane + " & 0xfffffff8u) | (0x7u - (" + lane + " & 0x7u)))", "true"};
        if (control >= 0x150u && control <= 0x15fu) return {"(" + row + " | " + Hex(control & 0xfu) + ")", "true"};
        if (control >= 0x160u && control <= 0x16fu) return {"(" + lane + " ^ " + Hex(control & 0xfu) + ")", "true"};
        throw std::runtime_error("MSL emitter: DPP control " + Decimal(control) + " is not supported");
    }

    std::string SwizzleTarget(std::uint32_t control, const std::string& lane) const {
        if ((control & 0xe000u) == 0xe000u) {
            const std::uint32_t mask = control & 0x1fu;
            const auto shift = 27u + static_cast<std::uint32_t>(std::popcount(mask));
            const auto kept = "(" + lane + " & " + Hex(mask | 0xffffffe0u) + ")";
            if (shift >= 32u) return kept;
            return "(" + kept + " | (reverse_bits(" + lane + ") >> " + Decimal(shift) + "u))";
        }
        if ((control & 0xc000u) == 0xc000u) {
            const std::uint32_t mask = control & 0x1fu;
            const std::uint32_t rotate = (control >> 5u) & 0x1fu;
            const std::uint32_t delta = (control & 0x400u) != 0u ? ((32u - rotate) & 0x1fu) : rotate;
            const auto own = "(" + lane + " & 0x1fu)";
            return "((" + lane + " & 0xffffffe0u) | (" + own + " & " + Hex(mask) + ") | (((" + own + " + " + Hex(delta) + ") & 0x1fu) & " + Hex((~mask) & 31u) + "))";
        }
        if ((control & 0x8000u) != 0u) return "((" + lane + " & 0xfffffffcu) | ((" + Hex(control) + " >> ((" + lane + " & 0x3u) << 1u)) & 0x3u))";
        return "((" + lane + " & 0xffffffe0u) | ((((" + lane + " & 0x1fu) & " + Hex(control & 0x1fu) + ") | " + Hex((control >> 5u) & 0x1fu) + ") ^ " + Hex((control >> 10u) & 0x1fu) + "))";
    }

    std::string WaveBallot(const IrValue& instruction, std::size_t index) const {
        if (halves == 2u) return "uint4(aps5_ballot(" + HalfArg(instruction, index, 0u) + ").x, aps5_ballot(" + HalfArg(instruction, index, 1u) + ").x, 0u, 0u)";
        return "aps5_ballot(" + Arg(instruction, index) + ")";
    }

    std::string InHalf(const std::string& lane) const {
        if (halves == 2u) return "ushort((" + lane + ") & 0x1fu)";
        return "ushort(" + lane + ")";
    }

    void ReadWaveLane(const IrValue& instruction, const std::string& lane) {
        const auto name = Name(instruction);
        Line("const uint " + name + "_l = " + lane + ";");
        if (halves == 1u) return Define(instruction, LaneRead(Arg(instruction, 0), "ushort(" + name + "_l)"));
        Line("const uint " + name + "_s0 = simd_shuffle(" + HalfArg(instruction, 0, 0u) + ", ushort(" + name + "_l & 0x1fu));");
        Line("const uint " + name + "_s1 = simd_shuffle(" + HalfArg(instruction, 0, 1u) + ", ushort(" + name + "_l & 0x1fu));");
        Define(instruction, "((" + name + "_l & 0x20u) != 0u ? " + name + "_s1 : " + name + "_s0)");
    }

    std::string LaneRead(const std::string& value, const std::string& lane) const {
        if (singleLaneHost) return value;
        return "simd_shuffle(" + value + ", " + lane + ")";
    }

    bool OneLaneWave() const {
        return singleLaneHost && halves == 1u && program.Resources().stage != IrShaderStage::Compute && target.subgroupSize < program.WaveSize();
    }

    void CheckOneLaneSource(const IrValue& instruction) const {
        if (!singleLaneHost) return;
        const auto outside = [&](const std::string& access) { throw MslNotYet(access + " outside the host subgroup of a one-lane wave"); };
        const auto immediate = [&](std::size_t index) -> std::optional<std::uint32_t> {
            const IrValue* value = instruction.Argument(index)->Resolve();
            if (value == nullptr || !value->HasImmediate()) return std::nullopt;
            return value->ImmediateU32();
        };
        switch (instruction.Opcode()) {
        case IrOpcode::ReadLane:
            if (const auto selector = immediate(1); selector && program.Resources().stage != IrShaderStage::Compute && halves == 1u) {
                const auto lane = *selector & (program.WaveSize() - 1u);
                if (program.WaveSize() == 64u && (lane & 31u) == 31u) throw MslNotYet("v_readlane_b32 of a half-wave reduction lane in a one-lane wave");
                if (target.subgroupSize < program.WaveSize() && lane >= target.subgroupSize) outside("v_readlane_b32 of lane " + Decimal(lane));
            } else if (OneLaneWave() && !LaneReductions::SelectsOwnLane(instruction.Argument(1)->Resolve(), instruction.Parent(), program)) {
                outside("v_readlane_b32 of a register-selected lane");
            }
            return;
        case IrOpcode::DppMoveU32:
            if (const auto lane = DppFirstLaneSource(instruction.Flags<DppMoveFlags>().control); OneLaneWave() && lane.value_or(0u) != 0u) outside("DPP read of lane " + Decimal(*lane));
            return;
        case IrOpcode::Permlane16U32: {
            const auto flags = instruction.Flags<PermlaneFlags>();
            if (flags.x16 && target.subgroupSize <= 16u && singleLaneHost && halves == 1u && program.Resources().stage != IrShaderStage::Compute && target.subgroupSize < program.WaveSize()) outside("v_permlanex16_b32 from lanes 16-31");
            if (!flags.x16 && OneLaneWave()) {
                const auto select = immediate(1);
                if (!select) outside("v_permlane16_b32 of a register-selected lane");
                if ((*select & 15u) != 0u) outside("v_permlane16_b32 of lane " + Decimal(*select & 15u));
            }
            return;
        }
        case IrOpcode::SwizzleU32: {
            const auto pattern = immediate(1).value_or(0u);
            if (const auto lane = DsSwizzleFirstLaneSource(pattern); OneLaneWave() && lane != 0u) outside("ds_swizzle_b32 of lane " + Decimal(lane));
            return;
        }
        case IrOpcode::BpermuteU32:
            if (!OneLaneWave()) return;
            if (const auto address = immediate(1)) {
                if (const auto lane = (*address >> 2u) & 31u; lane != 0u) outside("ds_bpermute_b32 of lane " + Decimal(lane));
                return;
            }
            if (!LaneReductions::AddressesOwnLane(instruction.Argument(1)->Resolve(), program)) outside("ds_bpermute_b32 of a register-selected lane");
            return;
        default: return;
        }
    }

    void CheckPixelLane(const IrValue& instruction) const {
        if (!pixelStage || instruction.Opcode() != IrOpcode::ReadLane) return;
        const IrValue* selector = instruction.Argument(1)->Resolve();
        if (!selector->HasImmediate()) return;
        const auto lane = selector->ImmediateU32() & (program.WaveSize() - 1u);
        if (program.WaveSize() == 64u ? (lane & 31u) == 31u : (lane & 15u) == 15u) throw MslNotYet("v_readlane_b32 of a reduction lane in a pixel function");
        if (lane >= target.subgroupSize) throw MslNotYet("v_readlane_b32 beyond the host subgroup in a pixel function");
    }

    bool QuadRead(std::uint32_t control) const {
        return pixelStage && control <= 0xffu && std::ranges::find(target.supportedCapabilities, DeviceFeature::GroupNonUniformQuad) != target.supportedCapabilities.end();
    }

    std::string QuadLane(const std::string& name, const std::string& value, std::uint32_t control) {
        if (control == (control & 3u) * 0x55u) {
            Line("const uint " + name + " = quad_broadcast(" + value + ", ushort(" + Decimal(control & 3u) + "));");
            return name;
        }
        const auto lane = SubgroupLane();
        for (std::uint32_t source = 0; source < 4u; ++source) Line("const uint " + name + Decimal(source) + " = quad_broadcast(" + value + ", ushort(" + Decimal(source) + "));");
        Line("const uint " + name + "_from = (" + Hex(control) + " >> ((" + lane + " & 0x3u) << 1u)) & 0x3u;");
        return "(" + name + "_from == 0u ? " + name + "0 : " + name + "_from == 1u ? " + name + "1 : " + name + "_from == 2u ? " + name + "2 : " + name + "3)";
    }

    static const char* ReductionName(IrOpcode opcode) {
        switch (opcode) {
        case IrOpcode::UMin32:
        case IrOpcode::SMin32: return "min";
        case IrOpcode::UMax32:
        case IrOpcode::SMax32: return "max";
        case IrOpcode::IAdd32: return "sum";
        case IrOpcode::BitwiseAnd32: return "and";
        case IrOpcode::BitwiseOr32: return "or";
        default: throw std::runtime_error("MSL emitter: a lane reduction has no SIMD-group operation");
        }
    }

    static std::string Reduced(const LaneReductions::WaveReduction& reduction, const std::string& scope, const std::string& value) {
        const auto call = scope + "_" + ReductionName(reduction.opcode);
        if (reduction.opcode != IrOpcode::SMin32 && reduction.opcode != IrOpcode::SMax32) return call + "(" + value + ")";
        return "as_type<uint>(" + call + "(as_type<int>(" + value + ")))";
    }

    std::string LaneSource(const IrValue& source) const {
        return source.HasImmediate() ? Literal(source) : Name(source);
    }

    bool ReducedLane(const IrValue& instruction) {
        const auto stage = program.Resources().stage;
        if (stage == IrShaderStage::Compute || halves != 1u) return false;
        if (instruction.Opcode() == IrOpcode::Permlane16U32) {
            if (!instruction.Flags<PermlaneFlags>().x16 || target.subgroupSize > 16u || !OneLaneWave() || !LaneReductions::CrossesElectedMaxScan(instruction, program)) return false;
            Define(instruction, Arg(instruction, 0));
            return true;
        }
        if (instruction.Opcode() != IrOpcode::ReadLane) return false;
        const IrValue* selector = instruction.Argument(1)->Resolve();
        if (!selector->HasImmediate()) return false;
        const auto lane = selector->ImmediateU32() & (program.WaveSize() - 1u);
        const auto* read = instruction.Argument(0);
        const bool halfLane = program.WaveSize() == 64u && (lane & 31u) == 31u;
        const bool upper = lane >= 32u;
        if (singleLaneHost) {
            if (!halfLane) return false;
            const auto elected = LaneReductions::MatchElectedMaxScan(read, program);
            const auto scan = elected ? elected : LaneReductions::MatchHalfWaveScan(read, stage, false);
            if (!scan || (!elected && scan->reduction->floating && !upper)) return false;
            Define(instruction, upper ? Hex(scan->reduction->identity) : LaneSource(*scan->source));
            return true;
        }
        if (!pixelStage || target.subgroupSize != 32u) return false;
        if (halfLane) {
            auto scan = LaneReductions::MatchHalfWaveScan(read, stage, false);
            if (!scan) scan = LaneReductions::MatchHalfWaveScan(read, stage, true);
            if (!scan) {
                scan = LaneReductions::MatchHalfWaveScan(read, stage, false, false, true);
                if (scan && (scan->reduction->floating || scan->reduction->opcode == IrOpcode::IAdd32)) scan.reset();
            }
            if (scan) {
                if (scan->reduction->floating && !upper) return false;
                const auto& reduction = *scan->reduction;
                if (upper) Define(instruction, Hex(reduction.identity));
                else Define(instruction, Reduced(reduction, "simd", scan->helperKeys ? Reduced(reduction, "quad", LaneSource(*scan->source)) : LaneSource(*scan->source)));
                return true;
            }
        }
        if ((lane & 15u) != 15u) return false;
        if (upper && program.WaveSize() != target.subgroupSize && !LaneReductions::UpperLanesReadZero(read, stage)) return false;
        auto rows = LaneReductions::MatchRowScan(read, stage, false);
        if (!rows) rows = LaneReductions::MatchRowScan(read, stage, true);
        if (!rows) return false;
        const auto identity = Hex(rows->reduction->identity);
        if (upper) Define(instruction, identity);
        else Define(instruction, Reduced(*rows->reduction, "simd", "((" + SubgroupLane() + " >> 4u) == " + Decimal(lane >> 4u) + "u ? " + LaneSource(*rows->source) + " : " + identity + ")"));
        return true;
    }

    void EmitCrossLane(const IrValue& instruction) {
        CrossLane();
        if (ReducedLane(instruction)) return;
        CheckOneLaneSource(instruction);
        CheckPixelLane(instruction);
        const auto a = [&](std::size_t index) { return Arg(instruction, index); };
        const auto name = Name(instruction);
        const auto lane = SubgroupLane();
        const auto waveMask = Hex(program.WaveSize() - 1u);
        switch (instruction.Opcode()) {
        case IrOpcode::Ballot: return Define(instruction, WaveBallot(instruction, 0));
        case IrOpcode::ReadFirstLane: return ReadWaveLane(instruction, "aps5_first_lane(" + WaveBallot(instruction, 1) + ")");
        case IrOpcode::ReadLane: return ReadWaveLane(instruction, "(" + a(1) + " & " + waveMask + ")");
        case IrOpcode::HalfSwapU32:
            if (halves != 2u) throw MslNotYet("half-wave exchange without two lanes per invocation");
            return Define(instruction, HalfArg(instruction, 0, half ^ 1u));
        case IrOpcode::WriteLane: return Define(instruction, "((" + lane + " == (" + a(1) + " & " + waveMask + ")) ? " + a(0) + " : " + a(2) + ")");
        case IrOpcode::DppMoveU32: {
            const auto flags = instruction.Flags<DppMoveFlags>();
            if (QuadRead(flags.control)) {
                const auto value = QuadLane(name + "_q", a(0), flags.control);
                if (flags.fetchInactive) return Define(instruction, value);
                return Define(instruction, "(" + QuadLane(name + "_a", "(" + a(1) + " ? 1u : 0u)", flags.control) + " != 0u ? " + value + " : 0u)");
            }
            const auto [targetLane, valid] = DppTarget(flags.control, lane);
            Line("const uint " + name + "_t = " + targetLane + ";");
            Line("const uint " + name + "_s = " + LaneRead(a(0), InHalf(name + "_t")) + ";");
            if (flags.fetchInactive) return Define(instruction, "(" + valid + " ? " + name + "_s : 0u)");
            Line("const uint4 " + name + "_b = " + WaveBallot(instruction, 1) + ";");
            return Define(instruction, "((" + valid + " && aps5_ballot_bit(" + name + "_b, " + name + "_t)) ? " + name + "_s : 0u)");
        }
        case IrOpcode::DppUpdateU32: {
            const auto flags = instruction.Flags<DppMoveFlags>();
            std::string write = "(" + a(2) + " && ((" + Hex(flags.bankMask) + " >> ((" + lane + " >> 2u) & 3u)) & 1u) != 0u && ((" + Hex(flags.rowMask) + " >> ((" + lane + " >> 4u) & 3u)) & 1u) != 0u";
            if (!flags.boundControl) {
                const auto [targetLane, valid] = DppTarget(flags.control, lane);
                write += " && " + valid;
                if (!flags.fetchInactive && QuadRead(flags.control)) {
                    write += " && " + QuadLane(name + "_a", "(" + a(2) + " ? 1u : 0u)", flags.control) + " != 0u";
                } else if (!flags.fetchInactive && (flags.control & DppMoveFlags::Lanes8) == 0u) {
                    Line("const uint4 " + name + "_b = " + WaveBallot(instruction, 2) + ";");
                    write += " && aps5_ballot_bit(" + name + "_b, " + targetLane + ")";
                }
            }
            return Define(instruction, write + ") ? " + a(0) + " : " + a(1));
        }
        case IrOpcode::Permlane16U32: {
            const auto flags = instruction.Flags<PermlaneFlags>();
            const auto rowBase = flags.x16 ? "((" + lane + " & 0xfffffff0u) ^ 0x10u)" : "(" + lane + " & 0xfffffff0u)";
            Line("const uint " + name + "_t = " + rowBase + " | ((((" + lane + " & 0xfu) >= 8u ? " + a(2) + " : " + a(1) + ") >> ((" + lane + " & 0x7u) << 2u)) & 0xfu);");
            Line("const uint " + name + "_s = " + LaneRead(a(0), InHalf(name + "_t")) + ";");
            if (flags.fetchInactive) return Define(instruction, name + "_s");
            Line("const uint4 " + name + "_b = " + WaveBallot(instruction, 3) + ";");
            return Define(instruction, "(aps5_ballot_bit(" + name + "_b, " + name + "_t) ? " + name + "_s : " + (flags.boundControl ? std::string("0u") : a(4)) + ")");
        }
        case IrOpcode::SwizzleU32: {
            const IrValue* control = instruction.Argument(1)->Resolve();
            const auto pattern = control->HasImmediate() ? control->ImmediateU32() : 0u;
            const auto swizzled = SwizzleTarget(pattern, lane);
            return Define(instruction, "aps5_masked_read(" + a(0) + ", " + (halves == 2u ? "(" + swizzled + " & 0x1fu)" : swizzled) + ", " + a(2) + ")");
        }
        case IrOpcode::BpermuteU32: {
            const auto from = halves == 2u ? "((" + a(1) + " >> 2u) & 0x1fu)" : "((" + lane + " & 0xffffffe0u) | ((" + a(1) + " >> 2u) & 0x1fu))";
            return Define(instruction, "aps5_masked_read(" + a(0) + ", " + from + ", " + a(2) + ")");
        }
        case IrOpcode::PermuteU32: return Define(instruction, "aps5_permute(" + a(0) + ", " + a(1) + ", " + a(2) + ", " + (halves == 2u ? std::string("aps5_lane") : lane) + ")");
        default: throw std::runtime_error("MSL emitter: not a cross-lane opcode");
        }
    }

    std::string SubgroupLane() {
        if (singleLaneHost) return "0u";
        if (halves == 2u) {
            usesLane = true;
            return half == 0u ? "aps5_lane" : "(aps5_lane + 0x20u)";
        }
        if (vertexStage) throw MslNotYet("cross-lane access in a vertex function on a SIMD-group host");
        if (!pixelStage && program.WaveSize() > target.subgroupSize) {
            usesIndex = true;
            return "(aps5_index & " + Hex(program.WaveSize() - 1u) + ")";
        }
        usesLane = true;
        return "aps5_lane";
    }

    std::string PixelBuiltin(std::uint32_t kind, std::uint32_t component) {
        switch (static_cast<StageInputKind>(kind)) {
        case StageInputKind::FragCoord:
            if (component > 3u) throw std::runtime_error("MSL emitter: builtin component out of range");
            usesPosition = true;
            return std::string("as_type<uint>(aps5_position.") + "xyzw"[component] + ")";
        case StageInputKind::FrontFacing:
            usesFrontFacing = true;
            return "(aps5_front_facing ? 0x3f800000u : 0xbf800000u)";
        case StageInputKind::HelperInvocation:
            return inputInfo.pixel->QuadMasked() ? "((aps5_helper || aps5_uncovered) ? 1u : 0u)" : "(aps5_helper ? 1u : 0u)";
        case StageInputKind::SampleMask: return GuestCoverage();
        case StageInputKind::SampleId: return ReordersSamples() ? "((aps5_order >> ((aps5_sample & 7u) << 2u)) & 7u)" : "aps5_sample";
        case StageInputKind::Layer:
            usesLayerInput = true;
            dispatchSpecs.emplace(PipelineSpecialization::MeshLayerBase, 0u);
            return "(aps5_layer + " + Spec(PipelineSpecialization::MeshLayerBase) + ")";
        case StageInputKind::RasterPrimitive:
            dispatchSpecs.emplace(PipelineSpecialization::RasterPrimitive, static_cast<std::uint32_t>(RasterPrimitive::Triangle));
            return Spec(PipelineSpecialization::RasterPrimitive);
        case StageInputKind::LayerExported:
            dispatchSpecs.emplace(PipelineSpecialization::LayerExported, 0u);
            return Spec(PipelineSpecialization::LayerExported);
        case StageInputKind::BaryCoordSmoothCenter:
        case StageInputKind::BaryCoordNoPerspectiveCenter:
        case StageInputKind::BaryCoordSmooth:
        case StageInputKind::BaryCoordNoPerspective: {
            if (component > 1u) throw std::runtime_error("MSL emitter: barycentric component out of range");
            const auto input = static_cast<StageInputKind>(kind);
            const bool linear = BarycentricInputOf(input) == StageInputKind::BaryCoordNoPerspective;
            const bool atSample = IteratesSamples() && input == BarycentricInputOf(input);
            (linear ? usesLinearBarycentric : usesBarycentric) = true;
            readsSampleBarycentric |= atSample;
            const auto weight = std::string(atSample ? "aps5_sample_barycentric" : linear ? "aps5_linear_barycentric" : "aps5_barycentric") + "." + "yz"[component];
            if (linear || !program.Metadata().barycentricBuiltinsUnnormalized) return "as_type<uint>(" + weight + ")";
            usesPosition = true;
            return "as_type<uint>(aps5_position.w > 0.0f ? " + weight + " : 0.0f)";
        }
        default: throw MslNotYet("builtin " + Decimal(kind) + " in a pixel function");
        }
    }

    std::string Builtin(std::uint32_t kind, std::uint32_t component) {
        if (pixelStage) return PixelBuiltin(kind, component);
        if (tess.stage != MslTessellation::Stage::None) return MslTessellation::Builtin(tess, static_cast<StageInputKind>(kind), component);
        if (component > 2u) throw std::runtime_error("MSL emitter: builtin component out of range");
        if (vertexStage) {
            switch (static_cast<StageInputKind>(kind)) {
            case StageInputKind::VertexIndex:
                usesVertexId = true;
                return "aps5_vertex_id";
            case StageInputKind::InstanceIndex:
                usesInstanceId = true;
                return "aps5_instance_id";
            case StageInputKind::BaseInstance:
                usesBaseInstance = true;
                return "aps5_base_instance";
            default: throw MslNotYet("builtin " + Decimal(kind) + " in a vertex function");
            }
        }
        const char* axis = component == 0u ? ".x" : component == 1u ? ".y" : ".z";
        if (halves == 2u) {
            const auto guest = "(((aps5_index & 0xffffffe0u) << 1u) + " + Hex(half * 32u) + " + (aps5_index & 0x1fu))";
            const auto local = [&](std::uint32_t axis) {
                std::uint32_t below = 1u;
                for (std::uint32_t lower = 0; lower < axis; ++lower) below *= workgroup[lower];
                return "((" + guest + " / " + Hex(below) + ") % " + Hex(workgroup[axis]) + ")";
            };
            switch (static_cast<StageInputKind>(kind)) {
            case StageInputKind::LocalInvocationIndex:
                usesIndex = true;
                return guest;
            case StageInputKind::LocalInvocationId:
                usesIndex = true;
                return local(component);
            case StageInputKind::GlobalInvocationId:
                usesIndex = true;
                return "(" + local(component) + " + " + Builtin(static_cast<std::uint32_t>(StageInputKind::WorkgroupId), component) + " * " + Hex(workgroup[component]) + ")";
            default: break;
            }
        }
        switch (static_cast<StageInputKind>(kind)) {
        case StageInputKind::LocalInvocationIndex:
            usesIndex = true;
            return "aps5_index";
        case StageInputKind::LocalInvocationId:
            usesLocal = true;
            return std::string("aps5_local") + axis;
        case StageInputKind::WorkgroupId: {
            if (splitState) return SplitGroup(component);
            usesGroup = true;
            usesOrigin = true;
            dispatchSpecs.emplace(PipelineSpecialization::WorkgroupOffsetBase + component, 0u);
            return std::string("((aps5_group") + axis + " + aps5_origin" + axis + ") + " + Spec(PipelineSpecialization::WorkgroupOffsetBase + component) + ")";
        }
        case StageInputKind::GlobalInvocationId: {
            if (splitState) return "(" + Builtin(static_cast<std::uint32_t>(StageInputKind::LocalInvocationId), component) + " + " + SplitGroup(component) + " * " + Hex(workgroup[component]) + ")";
            usesGlobal = true;
            usesOrigin = true;
            dispatchSpecs.emplace(PipelineSpecialization::WorkgroupOffsetBase + component, 0u);
            const auto size = Hex(workgroup[component]);
            return std::string("((aps5_global") + axis + " + aps5_origin" + axis + " * " + size + ") + " + Spec(PipelineSpecialization::WorkgroupOffsetBase + component) + " * " + size + ")";
        }
        case StageInputKind::DispatchThreadLimit:
            return ShaderDataDword(program.Metadata().bindings.DispatchThreadLimitDword() + component);
        default:
            throw MslNotYet("builtin " + Decimal(kind));
        }
    }

    std::string UserData(const IrValue& instruction) {
        const auto registerIndex = instruction.Argument(0)->Resolve()->Register().index;
        const auto& registers = program.Metadata().bindings.userDataRegisters;
        const auto found = std::lower_bound(registers.begin(), registers.end(), registerIndex);
        if (found == registers.end() || *found != registerIndex) return "0x0u";
        return ShaderDataDword(static_cast<std::uint32_t>(found - registers.begin()));
    }

    std::uint32_t BufferElement(std::uint32_t resource) const {
        for (const auto& descriptor : program.Metadata().bindings.descriptors) {
            if (descriptor.kind != RuntimeAbi::Binding::Buffers) continue;
            const auto found = std::find(descriptor.resources.begin(), descriptor.resources.end(), resource);
            if (found == descriptor.resources.end()) throw std::runtime_error("MSL emitter: buffer resource " + Decimal(resource) + " is absent from its descriptor group");
            return static_cast<std::uint32_t>(found - descriptor.resources.begin());
        }
        throw std::runtime_error("MSL emitter: the buffer descriptor group was not allocated");
    }

    std::string MemoryByteOffset(std::uint32_t element) {
        const IrBindingLayout& layout = program.Metadata().bindings;
        if (element >= layout.memoryOffsetCount) throw std::runtime_error("MSL emitter: buffer element without a memory offset");
        return "((" + ShaderDataDword(layout.memoryOffsetDword + element / 4u) + " >> " + Decimal((element % 4u) * 8u) + "u) & 0xffu)";
    }

    std::string BufferAccessMode(const MemoryInfo& memory) const {
        if (!memory.coherent) return requirements.coherentBuffers && program.Metadata().invalidatesCaches ? "1u" : "0u";
        return target.coherentBufferAtomics ? "2u" : "1u";
    }

    void CheckBuffer(const IrValue& instruction, const MemoryInfo& memory, bool subwords = false, bool formats = false) const {
        if (memory.kind != ResourceKind::Buffer) throw MslNotYet("buffer access of resource kind " + Decimal(static_cast<std::uint32_t>(memory.kind)));
        if (memory.gpuDescriptor) throw MslNotYet("buffer through a GPU descriptor");
        if (memory.formatted && !formats) throw MslNotYet("formatted buffer access");
        if (memory.coherent && std::ranges::find(target.supportedCapabilities, DeviceFeature::Int64Atomics) != target.supportedCapabilities.end()) throw MslNotYet("coherent buffer access with 64-bit atomics");
        if (memory.dataBits != 32u && !(subwords && (memory.dataBits == 8u || memory.dataBits == 16u))) throw MslNotYet("buffer access of " + Decimal(memory.dataBits) + " bits");
        const IrValue* handle = instruction.Argument(0)->Resolve();
        if (handle->Opcode() != IrOpcode::GetBufferResource || handle->ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
    }

    static bool EmptyDescriptor(const IrValue& handle) {
        const auto zero = [&](std::size_t word, std::uint32_t mask) {
            const IrValue* value = handle.Argument(word)->Resolve();
            return value->HasImmediate() && (value->ImmediateU32() & mask) == 0u;
        };
        return zero(2, 0xffffffffu) || (zero(0, 0xffffffffu) && zero(1, 0xffffu));
    }

    std::string BufferSetup(const IrValue& instruction, const MemoryInfo& memory, const std::string& prefix) {
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        const auto first = PipelineSpecialization::BufferBase + memory.resource * PipelineSpecialization::BufferWords;
        const auto element = BufferElement(memory.resource);
        const auto binding = UseBinding(RuntimeAbi::Binding::Buffers, element);
        const bool gcn = GcnGuestShaders();
        const auto baseHigh = gcn ? "(" + Arg(handle, 1) + " & " + Hex(GcnBufferWord1Mask) + ")" : Arg(handle, 1);
        std::string lane;
        if (vertexStage) {
            lane = "0u";
        } else if (halves == 2u) {
            lane = SubgroupLane();
        } else if (!pixelStage && program.WaveSize() > target.subgroupSize) {
            usesIndex = true;
            lane = "(aps5_index & " + Hex(program.WaveSize() - 1u) + ")";
        } else {
            lane = SubgroupLane();
        }
        std::string text;
        text += "const uint " + prefix + "word3 = " + Spec(first + 1u) + ";\n";
        text += "        const uint " + prefix + "index = " + Arg(instruction, 1) + " + (extract_bits(" + prefix + "word3, 23u, 1u) != 0u ? " + lane + " : 0u);\n";
        const auto records = vertexStage ? "(extract_bits(" + prefix + "word3, 23u, 1u) != 0u ? 0u : " + Arg(handle, 2) + ")" : Arg(handle, 2);
        text += "        const aps5_descriptor " + prefix + "d = aps5_buffer_descriptor(" + Arg(handle, 0) + ", " + baseHigh + ", " + records + ", " + Spec(first) + ", " + prefix + "word3, " + prefix + "index);\n";
        text += "        aps5_buffer " + prefix + "b;\n";
        const bool empty = EmptyDescriptor(handle);
        text += "        " + prefix + "b.data = " + (empty ? "nullptr" : "APS5_BUFFER_0_" + binding + "(" + Hex(element) + ")") + ";\n";
        text += "        " + prefix + "b.length = " + (empty ? "0u" : "APS5_BUFFER_BYTES_0_" + binding + "(" + Hex(element) + ") >> 2u") + ";\n";
        text += "        " + prefix + "b.byteOffset = " + MemoryByteOffset(element) + ";\n";
        text += "        " + prefix + "b.misalignment = " + Spec(first + 3u) + ";\n";
        text += "        " + prefix + "b.access = " + BufferAccessMode(memory) + ";";
        return text;
    }

    void BufferLoad(const IrValue& instruction, std::uint32_t components) {
        const auto& memory = Memory(instruction);
        if (memory.gpuDescriptor) return GpuBufferLoad(instruction, memory, components);
        if (memory.formatted) return FormattedLoad(instruction, memory, components);
        CheckBuffer(instruction, memory, components == 1u);
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        const auto bytes = memory.dataBits / 8u;
        Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        Line("    " + BufferSetup(instruction, memory, prefix));
        for (std::uint32_t component = 0; component < components; ++component) {
            const auto address = prefix + "a" + Decimal(component);
            Line("    const uint2 " + address + " = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + component * 4u) + ", " + Arg(instruction, 3) + ", " + Decimal(bytes) + "u);");
            const auto target = components == 1u ? name : name + "." + "xyzw"[component];
            const auto read = bytes == 4u ? "aps5_read_dword(" + prefix + "b, " + address + ".x, " + address + ".y != 0u)" : bytes == 2u ? "aps5_read_half(" + prefix + "b, " + address + ".x, " + address + ".y != 0u)" : "aps5_read_bits(" + prefix + "b, " + address + ".x, " + address + ".y != 0u, 8u)";
            Line("    " + target + " = " + read + ";");
        }
        Line("}");
    }

    std::string HalfBitsToFloatBits(const std::string& raw) const {
        if (!target.float16DenormPreserve) return "as_type<uint>(aps5_f16_decoded(" + raw + "))";
        const auto hardware = "float(as_type<half2>(" + raw + ").x)";
        if (target.float16WidenNans) return "as_type<uint>(" + hardware + ")";
        return "as_type<uint>(isnan(" + hardware + ") ? as_type<float>((as_type<uint>(as_type<int>(" + raw + " << 16u) >> 3)) | 0x7f800000u) : " + hardware + ")";
    }

    std::string BufferComponent(const BufferFormatInfo& info, std::uint32_t component, const std::string& raw) const {
        const auto bits = info.componentBits[component];
        if (info.format == IrBufferFormat::Format6E4Float) return component < 3u ? "aps5_ufloat6e4_bits(" + raw + ", " + FloatLiteral(std::ldexp(1.0f, 1 - 7 - 6)) + ")" : "aps5_unorm_bits(" + raw + ", " + Hex(bits) + ")";
        switch (info.type) {
        case FormatComponentType::Uint:
        case FormatComponentType::Sint: return raw;
        case FormatComponentType::Uscaled: return "as_type<uint>(float(" + raw + "))";
        case FormatComponentType::Sscaled: return "as_type<uint>(float(as_type<int>(" + raw + ")))";
        case FormatComponentType::Unorm: return "aps5_unorm_bits(" + raw + ", " + Hex(bits) + ")";
        case FormatComponentType::Snorm: {
            const auto negative = "(as_type<int>(" + raw + ") < 0)";
            const auto magnitude = "min(" + negative + " ? (0u - " + raw + ") : " + raw + ", " + Hex((1u << (bits - 1u)) - 1u) + ")";
            return "((" + negative + " ? 0x80000000u : 0u) | aps5_unorm_bits(" + magnitude + ", " + Hex(bits - 1u) + "))";
        }
        case FormatComponentType::Float: {
            if (bits == 32u) return raw;
            if (bits == 16u) return HalfBitsToFloatBits(raw);
            const auto mantissaBits = bits == 11u ? 6u : 5u;
            return "aps5_ufloat_bits(" + raw + ", " + Hex(mantissaBits) + ", " + FloatLiteral(std::ldexp(1.0f, 1 - 15 - static_cast<int>(mantissaBits))) + ")";
        }
        default: throw std::runtime_error("MSL emitter: buffer format component type is not supported");
        }
    }

    std::string HalfComponent(const BufferFormatInfo& info, std::uint32_t component, const std::string& raw) const {
        const auto bits = info.componentBits[component];
        if (info.type != FormatComponentType::Float && bits > 16u) {
            if (info.type == FormatComponentType::Uint) return "min(" + raw + ", 0xffffu)";
            if (info.type == FormatComponentType::Sint) return "(as_type<uint>(min(max(as_type<int>(" + raw + "), -32768), 32767)) & 0xffffu)";
            throw std::runtime_error("MSL emitter: D16 conversion of a component wider than 16 bits is not supported");
        }
        switch (info.type) {
        case FormatComponentType::Uint:
        case FormatComponentType::Sint: return "(" + raw + " & 0xffffu)";
        case FormatComponentType::Unorm: return "aps5_norm_half(" + raw + ", " + Hex((1u << bits) - 1u) + ")";
        case FormatComponentType::Snorm: {
            const auto maximum = Hex((1u << (bits - 1u)) - 1u);
            return "(aps5_half_sign(" + raw + ") | aps5_norm_half(min(aps5_magnitude(" + raw + "), " + maximum + "), " + maximum + "))";
        }
        case FormatComponentType::Uscaled: return "aps5_integer_half(" + raw + ")";
        case FormatComponentType::Sscaled: return "(aps5_half_sign(" + raw + ") | aps5_integer_half(aps5_magnitude(" + raw + ")))";
        case FormatComponentType::Float:
            if (bits == 16u) return "(" + raw + " & 0xffffu)";
            return "aps5_small_float_rtz(" + BufferComponent(info, component, raw) + ", 10u, true)";
        default: throw std::runtime_error("MSL emitter: buffer format component type is not supported");
        }
    }

    static std::string HalfPrelude() {
        return R"(static inline uint aps5_half_sign(uint raw) {
    return as_type<int>(raw) < 0 ? 0x8000u : 0u;
}
static inline uint aps5_magnitude(uint raw) {
    return as_type<int>(raw) < 0 ? 0u - raw : raw;
}
static inline uint aps5_norm_half(uint value, uint maximum) {
    if (value == 0u) return 0u;
    const uint width = 32u - clz(maximum);
    const uint first = 9u + width - (31u - clz(value));
    const uint shift = min((value << first) < 1024u * maximum ? first + 1u : first, 24u);
    const uint scaled = value << shift;
    const uint quotient = scaled / maximum;
    const uint remainder = scaled % maximum;
    const uint rounded = quotient + (remainder > (maximum >> 1u) ? 1u : 0u);
    return ((25u - shift) << 10u) + rounded - 1024u;
}
static inline uint aps5_integer_half(uint value) {
    if (value == 0u) return 0u;
    const uint msb = 31u - clz(value);
    const bool wide = msb > 10u;
    const uint left = wide ? 0u : 10u - msb;
    const uint right = wide ? msb - 10u : 0u;
    const uint quotient = (value << left) >> right;
    const uint unit = 1u << right;
    const uint remainder = value & (unit - 1u);
    const uint halfway = unit >> 1u;
    const bool up = wide && (remainder > halfway || (remainder == halfway && (quotient & 1u) != 0u));
    const uint rounded = quotient + (up ? 1u : 0u);
    return min(((msb + 15u) << 10u) + rounded - 1024u, 0x7bffu);
}
)";
    }

    struct GpuAccess {
        std::string pc;
        std::string coherent;
        std::string probe;
    };

    void FormattedComponents(const IrValue& instruction, const MemoryInfo& memory, const BufferFormatInfo& info, std::uint32_t components, const std::string& base, const std::string& prefix, const std::string& target, const GpuAccess* gpu = nullptr) {
        if (info.componentCount == 0u || info.componentCount > 4u) throw std::runtime_error("MSL emitter: a buffer format has no components");
        std::string selectors[4];
        std::string selected[4];
        for (std::uint32_t output = 0; output < components; ++output) {
            selectors[output] = memory.typed ? Hex(output < info.componentCount ? 4u + output : 0u) : FoldedField(base + "word3", output * 3u, 3u);
            selected[output] = "((" + selectors[output] + " - 4u) % " + Hex(info.componentCount) + ")";
        }
        std::string inBounds = "true";
        std::string required[4];
        std::string addresses[4];
        for (std::uint32_t component = 0; component < info.componentCount; ++component) {
            required[component] = "false";
            for (std::uint32_t output = 0; output < components; ++output) required[component] = "(" + required[component] + " || (" + selectors[output] + " >= 4u && " + selected[output] + " == " + Hex(component) + "))";
            Line("const bool " + prefix + "r" + Decimal(component) + " = " + required[component] + ";");
            required[component] = prefix + "r" + Decimal(component);
            addresses[component] = prefix + "a" + Decimal(component);
            const auto bytes = info.packedBitfield ? 4u : info.componentBits[component] / 8u;
            Line("const uint2 " + addresses[component] + " = aps5_byte_address(" + base + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + GetFormatComponentByteOffset(info, component)) + ", " + Arg(instruction, 3) + ", " + Decimal(bytes) + "u);");
            inBounds = "(" + inBounds + " && (!" + required[component] + " || " + addresses[component] + ".y != 0u))";
            if (gpu != nullptr) {
                Line("ulong " + prefix + "g" + Decimal(component) + " = 0ul;");
                Line("if (!aps5_stop) " + prefix + "g" + Decimal(component) + " = aps5_bda_move(aps5_b, " + base + "base, ulong(" + addresses[component] + ".x), false, " + gpu->pc + ", aps5_stop);");
            }
        }
        Line("const bool " + prefix + "in = " + inBounds + ";");
        std::string values[4];
        for (std::uint32_t component = 0; component < info.componentCount; ++component) {
            const auto bits = info.componentBits[component];
            const auto readBits = info.packedBitfield ? 32u : bits;
            const auto value = prefix + "v" + Decimal(component);
            Line("uint " + value + " = 0u;");
            Line("if (" + std::string(gpu != nullptr ? "!aps5_stop && " : "") + prefix + "in && " + required[component] + ") {");
            ++indent;
            std::string raw = readBits == 32u ? "aps5_read_dword(" + base + "b, " + addresses[component] + ".x, true)" : "aps5_read_bits(" + base + "b, " + addresses[component] + ".x, true, " + Decimal(readBits) + "u)";
            if (gpu != nullptr) {
                const auto guest = prefix + "g" + Decimal(component);
                Line("uint " + value + "_bits = 0u;");
                if (readBits == 32u) {
                    Line(value + "_bits = aps5_bda_read(aps5_b, " + guest + ", 0u, 1u, " + gpu->pc + ", " + gpu->coherent + ", " + gpu->probe + ", aps5_stop).x;");
                } else {
                    Line("aps5_bda_overflow(aps5_b, " + guest + ", " + Decimal(readBits / 8u) + "u, " + gpu->pc + ", aps5_stop);");
                    Line("if (!aps5_stop) " + value + "_bits = aps5_bda_bytes(aps5_b, " + guest + ", " + Decimal(readBits / 8u) + "u, " + gpu->pc + ", " + gpu->coherent + ", aps5_stop);");
                }
                raw = value + "_bits";
            }
            if (bits != 32u) {
                const auto offset = Decimal(info.packedBitfield ? info.componentBitOffset[component] : 0u) + "u";
                raw = IsSignedFormatComponent(info.type) ? "as_type<uint>(extract_bits(as_type<int>(" + raw + "), " + offset + ", " + Decimal(bits) + "u))" : "extract_bits(" + raw + ", " + offset + ", " + Decimal(bits) + "u)";
            }
            Line("const uint " + value + "_raw = " + raw + ";");
            Line(value + " = " + (memory.d16 ? HalfComponent(info, component, value + "_raw") : BufferComponent(info, component, value + "_raw")) + ";");
            --indent;
            Line("}");
            values[component] = value;
        }
        const bool integer = info.type == FormatComponentType::Uint || info.type == FormatComponentType::Sint;
        const auto one = Hex(integer ? 1u : memory.d16 ? 0x3c00u : 0x3f800000u);
        for (std::uint32_t output = 0; output < components; ++output) {
            auto value = values[0];
            for (std::uint32_t component = 1; component < info.componentCount; ++component) value = "(" + selected[output] + " == " + Hex(component) + " ? " + values[component] + " : " + value + ")";
            value = "(" + selectors[output] + " == 1u ? " + one + " : " + value + ")";
            value = "(" + selectors[output] + " == 0u ? 0u : " + value + ")";
            Line((components == 1u ? target : target + "." + "xyzw"[output]) + " = " + value + ";");
        }
    }

    void GpuDescriptorSetup(const IrValue& instruction, const IrValue& handle, const std::string& prefix, const std::string& lane, const std::string& pc) {
        Line("const uint " + prefix + "w1 = " + Arg(handle, 1) + ";");
        Line("const uint " + prefix + "w3 = " + Arg(handle, 3) + ";");
        Line("const ulong " + prefix + "base = ulong(" + Arg(handle, 0) + ") | (ulong(" + prefix + "w1 & 0xffffu) << 32u);");
        Line("const bool " + prefix + "invalid = extract_bits(" + prefix + "w3, 30u, 2u) != 0u" + (vertexStage ? " || extract_bits(" + prefix + "w3, 23u, 1u) != 0u" : std::string()) + ";");
        Line("const uint " + prefix + "index = " + Arg(instruction, 1) + " + (extract_bits(" + prefix + "w3, 23u, 1u) != 0u ? " + lane + " : 0u);");
        Line("if (" + prefix + "invalid) {");
        Line("    aps5_bda_fault(aps5_b, " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::InvalidDescriptor)) + "u, " + prefix + "base, 0u, " + pc + ");");
        Line("    aps5_stop = true;");
        Line("}");
        Line("aps5_descriptor " + prefix + "d = aps5_buffer_descriptor(" + Arg(handle, 0) + ", " + prefix + "w1, " + Arg(handle, 2) + ", " + prefix + "w1, " + prefix + "w3, " + prefix + "index);");
        Line(prefix + "d.valid = !" + prefix + "invalid && " + prefix + "base != 0ul;");
    }

    std::string GpuBufferLane() {
        if (vertexStage) return "0u";
        if (!pixelStage && halves != 2u && program.WaveSize() > target.subgroupSize) {
            usesIndex = true;
            return "(aps5_index & " + Hex(program.WaveSize() - 1u) + ")";
        }
        return SubgroupLane();
    }

    void WriteGuest(const std::string& address, const std::string& value, std::uint32_t bytes, const GpuAccess& access) {
        const auto overflow = "aps5_bda_overflow(aps5_b, " + address + ", " + Decimal(bytes) + "u, " + access.pc + ", aps5_stop);";
        Line(bytes == 4u ? "if (!aps5_stop && (" + address + " & 3ul) != 0ul) " + overflow : "if (!aps5_stop) " + overflow);
        Line("if (!aps5_stop) aps5_bda_store(aps5_b, " + address + ", " + value + ", " + Decimal(bytes) + "u, " + access.pc + ", " + access.coherent + ");");
    }

    void GpuFormattedStore(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t components) {
        if (!dma || !program.Info().bdaWrites) throw std::runtime_error("MSL emitter: a buffer store through a GPU descriptor in a program without BDA writes");
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        if (handle.Opcode() != IrOpcode::GetBufferResource || handle.ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
        formatsBuffers = true;
        storesImages = true;
        const auto prefix = "s" + Name(instruction) + "_";
        const auto data = Arg(instruction, instruction.ArgumentCount() - 2u);
        const GpuAccess access{Pc(instruction), Coherent(memory), std::string()};
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        GpuDescriptorSetup(instruction, handle, prefix, GpuBufferLane(), access.pc);
        const IrValue* word = handle.Argument(3)->Resolve();
        if (memory.typed) {
            const auto info = GetFormatInfo(DecodeTBufferFormat(memory.dataFormat, memory.numberFormat));
            if (info.type == FormatComponentType::Unknown) throw std::runtime_error("MSL emitter: a typed buffer access has an invalid format");
            FormattedStoreComponents(instruction, memory, info, components, prefix, prefix, data, &access);
        } else if (word->HasImmediate()) {
            const auto format = static_cast<IrBufferFormat>((word->ImmediateU32() >> 12u) & 0x7fu);
            if (format == IrBufferFormat::Invalid) throw std::runtime_error("MSL emitter: a formatted buffer access has an invalid constant format");
            FormattedStoreComponents(instruction, memory, GetFormatInfo(format), components, prefix, prefix, data, &access);
        } else {
            constexpr auto count = static_cast<std::uint32_t>(IrBufferFormat::Format32_32_32_32Float);
            Line("if (!aps5_stop) {");
            ++indent;
            Line("switch (extract_bits(" + prefix + "w3, 12u, 7u)) {");
            for (std::uint32_t index = 1; index <= count; ++index) {
                Line("case " + Decimal(index) + "u: {");
                ++indent;
                FormattedStoreComponents(instruction, memory, GetFormatInfo(static_cast<IrBufferFormat>(index)), components, prefix, prefix + "f" + Decimal(index) + "_", data, &access);
                Line("break;");
                --indent;
                Line("}");
            }
            Line("default:");
            Line("    aps5_bda_fault(aps5_b, " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::InvalidDescriptor)) + "u, " + prefix + "base, 0u, " + access.pc + ");");
            Line("    aps5_stop = true;");
            Line("    break;");
            Line("}");
            --indent;
            Line("}");
        }
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    void GpuBufferStore(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t components) {
        if (memory.kind != ResourceKind::Buffer) throw MslNotYet("buffer access of resource kind " + Decimal(static_cast<std::uint32_t>(memory.kind)));
        if (GcnGuestShaders()) throw MslNotYet("GCN buffer through a GPU descriptor");
        if (memory.formatted) return GpuFormattedStore(instruction, memory, components);
        if (memory.dataBits != 32u && !(components == 1u && (memory.dataBits == 8u || memory.dataBits == 16u))) throw MslNotYet("buffer access of " + Decimal(memory.dataBits) + " bits");
        if (!dma || !program.Info().bdaWrites) throw std::runtime_error("MSL emitter: a buffer store through a GPU descriptor in a program without BDA writes");
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        if (handle.Opcode() != IrOpcode::GetBufferResource || handle.ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
        const auto lane = GpuBufferLane();
        const auto prefix = "s" + Name(instruction) + "_";
        const auto pc = Pc(instruction);
        const auto bytes = memory.dataBits / 8u;
        const GpuAccess access{pc, Coherent(memory), std::string()};
        const auto data = Arg(instruction, instruction.ArgumentCount() - 2u);
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        GpuDescriptorSetup(instruction, handle, prefix, lane, pc);
        for (std::uint32_t component = 0; component < components; ++component) {
            const auto a = prefix + "a" + Decimal(component);
            const auto g = prefix + "g" + Decimal(component);
            const auto value = components == 1u ? data : data + "." + "xyzw"[component];
            Line("const uint2 " + a + " = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + component * 4u) + ", " + Arg(instruction, 3) + ", " + Decimal(bytes) + "u);");
            Line("ulong " + g + " = 0ul;");
            Line("if (!aps5_stop) " + g + " = aps5_bda_move(aps5_b, " + prefix + "base, ulong(" + a + ".x), false, " + pc + ", aps5_stop);");
            Line("if (!aps5_stop && " + a + ".y != 0u) {");
            ++indent;
            WriteGuest(g, value, bytes, access);
            --indent;
            Line("}");
        }
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    void GpuFormattedLoad(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t components) {
        halfComponents |= memory.d16;
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        if (handle.Opcode() != IrOpcode::GetBufferResource || handle.ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
        formatsBuffers = true;
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        const GpuAccess read{Pc(instruction), Coherent(memory), BdaByteReads() ? std::string("false") : std::string("true")};
        const auto invalid = "aps5_bda_fault(aps5_b, " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::InvalidDescriptor)) + "u, " + prefix + "base, 0u, " + read.pc + ");";
        Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        GpuDescriptorSetup(instruction, handle, prefix, GpuBufferLane(), read.pc);
        Line("const uint " + prefix + "word3 = " + prefix + "w3;");
        if (memory.typed) {
            const auto info = GetFormatInfo(DecodeTBufferFormat(memory.dataFormat, memory.numberFormat));
            if (info.type == FormatComponentType::Unknown) throw std::runtime_error("MSL emitter: a typed buffer access has an invalid format");
            FormattedComponents(instruction, memory, info, components, prefix, prefix, name, &read);
        } else {
            std::string selectorFault = "false";
            for (std::uint32_t output = 0; output < components; ++output) {
                const auto selector = "extract_bits(" + prefix + "w3, " + Decimal(output * 3u) + "u, 3u)";
                selectorFault += " || " + selector + " == 2u || " + selector + " == 3u";
            }
            Line("if (!aps5_stop && (" + selectorFault + ")) {");
            Line("    " + invalid);
            Line("    aps5_stop = true;");
            Line("}");
            const IrValue* word = handle.Argument(3)->Resolve();
            if (word->HasImmediate()) {
                const auto format = static_cast<IrBufferFormat>((word->ImmediateU32() >> 12u) & 0x7fu);
                if (format == IrBufferFormat::Invalid) throw std::runtime_error("MSL emitter: a formatted buffer access has an invalid constant format");
                FormattedComponents(instruction, memory, GetFormatInfo(format), components, prefix, prefix, name, &read);
            } else {
                constexpr auto count = static_cast<std::uint32_t>(IrBufferFormat::Format32_32_32_32Float);
                Line("if (!aps5_stop) {");
                ++indent;
                Line("switch (extract_bits(" + prefix + "w3, 12u, 7u)) {");
                for (std::uint32_t index = 1; index <= count; ++index) {
                    Line("case " + Decimal(index) + "u: {");
                    ++indent;
                    FormattedComponents(instruction, memory, GetFormatInfo(static_cast<IrBufferFormat>(index)), components, prefix, prefix + "f" + Decimal(index) + "_", name, &read);
                    Line("break;");
                    --indent;
                    Line("}");
                }
                Line("default:");
                Line("    " + invalid);
                Line("    aps5_stop = true;");
                Line("    break;");
                Line("}");
                --indent;
                Line("}");
            }
        }
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    void GpuBufferLoad(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t components) {
        if (memory.kind != ResourceKind::Buffer) throw MslNotYet("buffer access of resource kind " + Decimal(static_cast<std::uint32_t>(memory.kind)));
        if (GcnGuestShaders()) throw MslNotYet("GCN buffer through a GPU descriptor");
        if (!dma) throw std::runtime_error("MSL emitter: a buffer through a GPU descriptor in a program without BDA access");
        if (memory.formatted) return GpuFormattedLoad(instruction, memory, components);
        if (memory.dataBits != 32u && !(components == 1u && (memory.dataBits == 8u || memory.dataBits == 16u))) throw MslNotYet("buffer access of " + Decimal(memory.dataBits) + " bits");
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        if (handle.Opcode() != IrOpcode::GetBufferResource || handle.ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
        std::string lane;
        if (vertexStage) {
            lane = "0u";
        } else if (!pixelStage && halves != 2u && program.WaveSize() > target.subgroupSize) {
            usesIndex = true;
            lane = "(aps5_index & " + Hex(program.WaveSize() - 1u) + ")";
        } else {
            lane = SubgroupLane();
        }
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        const auto pc = Pc(instruction);
        const auto bytes = memory.dataBits / 8u;
        const auto probe = BdaByteReads() ? std::string("false") : std::string("true");
        const auto coherent = Coherent(memory);
        Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        GpuDescriptorSetup(instruction, handle, prefix, lane, pc);
        const auto target = [&](std::uint32_t component) { return components == 1u ? name : name + "." + "xyzw"[component]; };
        const auto addressOf = [&](std::uint32_t component) {
            const auto a = prefix + "a" + Decimal(component);
            Line("const uint2 " + a + " = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + component * 4u) + ", " + Arg(instruction, 3) + ", " + Decimal(bytes) + "u);");
            Line("ulong " + prefix + "g" + Decimal(component) + " = 0ul;");
            Line("if (!aps5_stop) " + prefix + "g" + Decimal(component) + " = aps5_bda_move(aps5_b, " + prefix + "base, ulong(" + a + ".x), false, " + pc + ", aps5_stop);");
        };
        const auto readOne = [&](std::uint32_t component) {
            const auto a = prefix + "a" + Decimal(component);
            const auto g = prefix + "g" + Decimal(component);
            if (bytes == 4u) {
                Line("if (!aps5_stop && " + a + ".y != 0u) " + target(component) + " = aps5_bda_read(aps5_b, " + g + ", 0u, 1u, " + pc + ", " + coherent + ", " + probe + ", aps5_stop).x;");
                return;
            }
            Line("if (!aps5_stop && " + a + ".y != 0u) {");
            Line("    aps5_bda_overflow(aps5_b, " + g + ", " + Decimal(bytes) + "u, " + pc + ", aps5_stop);");
            Line("    if (!aps5_stop) " + target(component) + " = aps5_bda_bytes(aps5_b, " + g + ", " + Decimal(bytes) + "u, " + pc + ", " + coherent + ", aps5_stop);");
            Line("}");
        };
        const bool span = bytes == 4u && components > 1u && !BdaByteReads();
        if (span) {
            for (std::uint32_t component = 0; component < components; ++component) addressOf(component);
            std::string contiguous = prefix + "a0.y != 0u";
            for (std::uint32_t component = 1; component < components; ++component) contiguous += " && " + prefix + "a" + Decimal(component) + ".y != 0u && " + prefix + "g" + Decimal(component) + " == " + prefix + "g0 + " + Decimal(component * 4u) + "ul";
            Line("if (!aps5_stop && " + contiguous + ") {");
            Line("    const uint4 " + prefix + "v = aps5_bda_read(aps5_b, " + prefix + "g0, 0u, " + Hex((1u << components) - 1u) + ", " + pc + ", " + coherent + ", " + probe + ", aps5_stop);");
            Line("    " + name + " = " + (components == 2u ? prefix + "v.xy" : components == 3u ? prefix + "v.xyz" : prefix + "v") + ";");
            Line("} else {");
            ++indent;
            for (std::uint32_t component = 0; component < components; ++component) readOne(component);
            --indent;
            Line("}");
        } else {
            for (std::uint32_t component = 0; component < components; ++component) {
                addressOf(component);
                readOne(component);
            }
        }
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    std::string FormattedAccess(const IrValue& instruction, const MemoryInfo& memory) const {
        const auto active = Arg(instruction, instruction.ArgumentCount() - 1u);
        if (memory.typed) return active;
        return active + " && " + Spec(PipelineSpecialization::BufferBase + memory.resource * PipelineSpecialization::BufferWords + 1u) + " != 0u";
    }

    void FormattedLoad(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t components) {
        CheckBuffer(instruction, memory, false, true);
        halfComponents |= memory.d16;
        formatsBuffers = true;
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + FormattedAccess(instruction, memory) + ") {");
        ++indent;
        Line(BufferSetup(instruction, memory, prefix));
        Line("if (" + prefix + "d.valid) {");
        ++indent;
        if (memory.typed) {
            const auto info = GetFormatInfo(DecodeTBufferFormat(memory.dataFormat, memory.numberFormat));
            if (info.type == FormatComponentType::Unknown) throw std::runtime_error("MSL emitter: a typed buffer access has an invalid format");
            FormattedComponents(instruction, memory, info, components, prefix, prefix, name);
        } else {
            constexpr auto count = static_cast<std::uint32_t>(IrBufferFormat::Format32_32_32_32Float);
            Line("switch (" + FoldedField(prefix + "word3", 12u, 7u) + ") {");
            for (std::uint32_t index = 1; index <= count; ++index) {
                Line("case " + Decimal(index) + "u: {");
                ++indent;
                FormattedComponents(instruction, memory, GetFormatInfo(static_cast<IrBufferFormat>(index)), components, prefix, prefix + "f" + Decimal(index) + "_", name);
                Line("break;");
                --indent;
                Line("}");
            }
            Line("default: break;");
            Line("}");
        }
        --indent;
        Line("}");
        --indent;
        Line("}");
    }

    void ReadConstBuffer(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        if (memory.planningOnly) return;
        if (memory.kind != ResourceKind::ScalarBuffer) throw std::runtime_error("MSL emitter: ReadConstBuffer must read a scalar buffer resource");
        if (memory.coherent) throw MslNotYet("coherent scalar buffer access");
        const IrValue* handle = instruction.Argument(0)->Resolve();
        if (handle->Opcode() != IrOpcode::GetBufferResource || handle->ArgumentCount() != 4u) throw std::runtime_error("MSL emitter: ReadConstBuffer requires a runtime four-dword V#");
        if (memory.gpuDescriptor) return ReadConstBufferAddress(instruction, *handle);
        const auto first = PipelineSpecialization::BufferBase + memory.resource * PipelineSpecialization::BufferWords;
        const auto element = BufferElement(memory.resource);
        const auto binding = UseBinding(RuntimeAbi::Binding::Buffers, element);
        const auto baseHigh = GcnGuestShaders() ? "(" + Arg(*handle, 1) + " & " + Hex(GcnBufferWord1Mask) + ")" : Arg(*handle, 1);
        const auto prefix = Name(instruction) + "_";
        Line("const aps5_buffer " + prefix + "b = {APS5_BUFFER_0_" + binding + "(" + Hex(element) + "), APS5_BUFFER_BYTES_0_" + binding + "(" + Hex(element) + ") >> 2u, " + MemoryByteOffset(element) + ", 0u, " + BufferAccessMode(memory) + "};");
        Define(instruction, "aps5_read_const(" + prefix + "b, " + Spec(first) + ", " + Arg(*handle, 2) + ", " + Arg(*handle, 0) + ", " + baseHigh + ", " + Arg(instruction, 1) + ", " + Hex(memory.offset) + ", " + Spec(first + 3u) + " == 0u && " + Spec(first + 2u) + " == 0u)");
    }

    bool CoherentImageKind(DescriptorBindingKind kind) const {
        return std::ranges::any_of(program.Info().images, [&](const ImageResource& image) {
            return image.narrowAtomicCompatible && std::ranges::any_of(ResourceMaterializer::RuntimeImageModes(image), [&](const ImageResource& mode) { return NarrowImageAtomicBits(mode) != 0u && DescriptorBindingForImage(mode) == kind; });
        });
    }

    std::string TexelLock(std::span<const std::string> coordinates) {
        return AtomicLock(MslTexelLockSlot(coordinates));
    }

    std::string AtomicLock(const std::string& slot) {
        for (std::uint32_t word = 0; word < PipelineSpecialization::AtomicLockTableWords; ++word) dispatchSpecs.emplace(PipelineSpecialization::AtomicLockTableBase + word, 0u);
        return "reinterpret_cast<device atomic_uint*>((ulong(" + Spec(PipelineSpecialization::AtomicLockTableBase) + ") | (ulong(" + Spec(PipelineSpecialization::AtomicLockTableBase + 1u) + ") << 32u)) + (ulong(" + slot + " & " + Hex(RuntimeAbi::AtomicLockCount - 1u) + ") << 2u))";
    }

    std::string QwordLock(const std::string& guest) {
        atomicLocks = true;
        return AtomicLock("aps5_qword_lock_slot(" + guest + ")");
    }

    void SetLdsSize(std::uint32_t dwords) {
        if (deviceLds && program.Info().sharedMemoryBytes != dwords * 4u) throw std::runtime_error("MSL emitter: device memory LDS does not match the compute program's LDS size");
        ldsDwords = dwords;
    }

    std::string LdsSpace() const {
        return deviceLds ? "device" : "threadgroup";
    }

    std::string LdsAtomic(const char* type = "atomic_uint") const {
        return "reinterpret_cast<" + LdsSpace() + " " + type + "*>";
    }

    std::string LdsText(std::string text) const {
        if (!deviceLds) return text;
        for (const auto& [from, to] : {std::pair<std::string_view, std::string_view>{"mem_flags::mem_threadgroup", "mem_flags::mem_device"}, {"threadgroup uchar*", "device uchar*"}, {"threadgroup uint*", "device uint*"}, {"threadgroup atomic_uint*", "device atomic_uint*"}, {"threadgroup aps5_lds_half*", "device aps5_lds_half*"}}) {
            for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) text.replace(at, from.size(), to);
        }
        return text;
    }

    std::string DeviceLdsStart() const {
        std::string text = "    const uint aps5_lds_group = (aps5_group.z * aps5_groups.y + aps5_group.y) * aps5_groups.x + aps5_group.x;\n";
        text += "    device uint* const aps5_lds = " + (target.argumentTable ? HeadSlot(ArgumentTableAbi::Head::WorkgroupMemory) : std::string("aps5_set1.memory")) + " + aps5_lds_group * " + Decimal(WorkgroupMemoryStrideDwords(program.Info())) + "u;\n";
        return text;
    }

    std::string LdsLock() const {
        return LdsAtomic() + "(&aps5_lds[" + Hex(ldsDwords) + "])";
    }

    void Locked(const std::string& name, const std::string& space, const std::string& lock, const std::string& fence, const std::string& statement) {
        atomicLocks = true;
        Line(space + " atomic_uint* const " + name + "lock = " + lock + ";");
        Line("bool " + name + "done = false;");
        Line("while (!" + name + "done) {");
        Line("    if (" + std::string(singleLaneHost ? "" : "simd_is_first() && ") + "aps5_atomic_lock_take(" + name + "lock)) {");
        Line("        " + fence);
        Line("        " + statement);
        Line("        " + fence);
        Line("        atomic_exchange_explicit(" + name + "lock, 0u, memory_order_relaxed);");
        Line("        " + name + "done = true;");
        Line("    }");
        Line("}");
    }

    void LockedQword(const std::string& name, const std::string& guest, const std::string& statement) {
        Locked(name, "device", QwordLock(guest), "atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);", statement);
    }

    void LockedLds(const std::string& name, const std::string& statement) {
        locksLds = true;
        usesIndex = true;
        Locked(name, LdsSpace(), LdsLock(), LdsFence(), statement);
    }

    void LdsAtomicStatement(const std::string& name, const std::string& statement) {
        if (requirements.ldsLock) return LockedLds(name, statement);
        Line(statement);
        Line(LdsFence());
    }

    void DeviceAtomicStatement(const std::string& name, const std::string& guest, const std::string& statement) {
        if (requirements.bufferInt64AtomicsExact) return LockedQword(name, guest, statement);
        Line(statement);
        if (!AtomicBarrierDisabled()) Line(DeviceAtomicFence());
    }

    std::string DeviceAtomicFence() const {
        return std::string("atomic_thread_fence(") + (target.deviceAtomicWorkgroupMemoryBarriers ? "mem_flags::mem_threadgroup" : "mem_flags::mem_device") + ", memory_order_seq_cst, thread_scope_device);";
    }

    void RefuseNativeAtomics64(std::uint32_t capability) const {
        if (std::ranges::find(target.supportedCapabilities, capability) != target.supportedCapabilities.end()) throw MslNotYet("64-bit atomics on a target with 64-bit atomics");
    }

    std::string Qword(const IrValue& instruction, std::size_t index) const {
        if (instruction.Argument(index)->Resolve()->Type() != IrType::U64) throw std::runtime_error("MSL emitter: an operand of a 64-bit atomic is not 64-bit");
        return Arg(instruction, index);
    }

    std::string FaultState() const {
        if (!faults || !faultBuffer) throw std::runtime_error("MSL emitter: a fault is reported without a fault buffer");
        return dma ? std::string("aps5_b") : "aps5_bda{aps5_fault, 0u, aps5_fault, " + Hex(static_cast<std::uint32_t>(program.Resources().stage)) + ", 0u}";
    }

    std::string TextureType(const ImageResource& image) const {
        const bool storage = image.resourceClass == ImageResourceClass::Storage;
        if (!storage && image.resourceClass != ImageResourceClass::Sampled) throw std::runtime_error("MSL emitter: an image has no resource class");
        if (storage && image.numericClass == IrTextureNumericClass::Sint) throw std::runtime_error("MSL emitter: a storage image is sint");
        if (image.depthCompare) {
            switch (image.dimension) {
            case RdnaImageDimension::Dim1D:
            case RdnaImageDimension::Dim2D: return "depth2d<float>";
            case RdnaImageDimension::Dim1DArray:
            case RdnaImageDimension::Dim2DArray: return "depth2d_array<float>";
            default: throw MslNotYet("depth-compare image of this dimension");
            }
        }
        std::string scalar;
        switch (image.numericClass) {
        case IrTextureNumericClass::Float: scalar = "float"; break;
        case IrTextureNumericClass::Uint: scalar = "uint"; break;
        case IrTextureNumericClass::Sint: scalar = "int"; break;
        default: throw std::runtime_error("MSL emitter: an image has no numeric class");
        }
        if (!storage && image.dimension == RdnaImageDimension::Dim2DMsaa) return "texture2d_ms<" + scalar + ">";
        if (!storage && image.dimension == RdnaImageDimension::Dim2DMsaaArray) return "texture2d_ms_array<" + scalar + ">";
        if (storage) scalar += image.atomic64 || CoherentImageKind(DescriptorBindingForImage(image)) ? ", access::read_write, memory_coherence_device" : ", access::read_write";
        switch (image.dimension) {
        case RdnaImageDimension::Dim1D:
        case RdnaImageDimension::Dim2D:
        case RdnaImageDimension::Dim2DMsaa: return "texture2d<" + scalar + ">";
        case RdnaImageDimension::Dim1DArray:
        case RdnaImageDimension::Dim2DArray:
        case RdnaImageDimension::Dim2DMsaaArray: return "texture2d_array<" + scalar + ">";
        case RdnaImageDimension::Dim3D: return "texture3d<" + scalar + ">";
        default: throw MslNotYet("multisampled image");
        }
    }

    std::string Texture(const ImageResource& image, std::uint32_t resource, std::uint32_t offset = 0u) {
        const auto type = TextureType(image);
        const auto kind = DescriptorBindingForImage(image);
        if (program.Info().images.at(resource).table != NoTable) {
            if (!table.active || offset != 0u) throw std::runtime_error("MSL emitter: an image table entry is used outside its table access");
            const auto binding = ImageBindingResourceClass(kind) == ImageResourceClass::Storage ? RuntimeAbi::Binding::ImageStorageTable : RuntimeAbi::Binding::ImageTable;
            if (!HasDescriptor(binding)) throw std::runtime_error("MSL emitter: an image table array was not allocated");
            const auto number = BindingNumber(binding);
            usesSet = true;
            usedBindings.emplace(number, 0u);
            imageKinds[BindingNumber(kind)] = type;
            return "APS5_TABLE_0_" + Decimal(number) + "(aps5_image_0_" + Decimal(BindingNumber(kind)) + ", " + table.element + ")";
        }
        const auto& descriptors = program.Metadata().bindings.descriptors;
        const auto group = std::find_if(descriptors.begin(), descriptors.end(), [&](const auto& descriptor) { return descriptor.kind == kind; });
        if (group == descriptors.end()) throw std::runtime_error("MSL emitter: an image's descriptor group was not allocated");
        const auto found = std::find(group->resources.begin(), group->resources.end(), resource);
        if (found == group->resources.end()) throw std::runtime_error("MSL emitter: an image is absent from its descriptor group");
        const auto element = static_cast<std::uint32_t>(found - group->resources.begin()) + offset;
        const auto place = ElementPlace(kind, element);
        const auto binding = UseBinding(kind, 0u);
        imageKinds[BindingNumber(kind)] = type;
        return "APS5_IMAGE_0_" + binding + "(" + place + ")";
    }

    std::string ImageAddressComponent(const IrValue& address, const MemoryInfo& memory, std::uint32_t component) const {
        const auto layout = GetRdnaImageAddressComponentLayout(memory.imageSampleFlags, component);
        const auto packed = layout.bitOffset / 32u;
        if (packed >= address.ArgumentCount()) throw std::runtime_error("MSL emitter: an image address component lies outside of the address operands");
        auto value = Arg(address, packed);
        if (layout.bitWidth == 16u) {
            if ((layout.bitOffset & 31u) != 0u) value = "(" + value + " >> 16u)";
            value = "(" + value + " & 0xffffu)";
        }
        return value;
    }

    std::string ImageSwizzle(std::uint32_t resource, std::uint32_t component) {
        if (program.Info().images.at(resource).table != NoTable) {
            if (!table.active) throw std::runtime_error("MSL emitter: an image table swizzle is used outside its table access");
            return "extract_bits(" + table.dword3 + ", " + Decimal(component * 3u) + "u, 3u)";
        }
        const auto id = PipelineSpecialization::ImageBase + resource * PipelineSpecialization::ImageWords + 1u + component;
        dispatchSpecs.emplace(id, component + 4u);
        return Spec(id);
    }

    std::string ImageSwizzleMode(std::uint32_t resource) {
        if (program.Info().images.at(resource).table != NoTable) {
            if (!table.active) throw std::runtime_error("MSL emitter: an image table swizzle mode is used outside its table access");
            return "extract_bits(" + table.dword3 + ", 20u, 5u)";
        }
        const auto id = PipelineSpecialization::PackedStoreSwizzleModeBase + resource;
        dispatchSpecs.emplace(id, 0u);
        return Spec(id);
    }

    std::string TableWord(const IrValue& instruction, std::uint32_t source, std::uint32_t index, std::size_t argument, const std::string& map, const std::string& name) {
        const IrValue& handle = *instruction.Argument(argument)->Resolve();
        const auto& sources = program.Resources().descriptorSources;
        if (handle.ArgumentCount() == 0u || source >= sources.size() || !sources[source].tableColumn.has_value()) throw std::runtime_error("MSL emitter: an image table handle has no column");
        const auto& column = *sources[source].tableColumn;
        const auto header = Hex(ImageTableAbi::TableHeader(index));
        const auto& parent = sources.at(column.heapSource).tableColumn;
        const auto lookup = [&](const std::string& at) {
            return "aps5_table_column(" + map + ", " + at + ", " + Arg(handle, 0) + ", " + Hex(column.addend) + ", " + Hex(column.stride) + ", " + Hex(column.offset) + ", " + (column.address ? "true" : "false") + ")";
        };
        if (!parent.has_value() && column.pointerKeyed) {
            if (!column.indirect || handle.ArgumentCount() < 3u) throw std::runtime_error("MSL emitter: a pointer-keyed image table has no pointer");
            Line("const aps5_table_word " + name + " = aps5_table_pointer(" + map + ", " + header + ", " + Arg(handle, 1) + ", " + Arg(handle, 2) + ");");
            return name;
        }
        if (!parent.has_value()) {
            Line("const aps5_table_word " + name + " = " + lookup(header) + ";");
            return name;
        }
        if (!parent->buffer || !parent->indirect || handle.ArgumentCount() < 3u) throw std::runtime_error("MSL emitter: a nested image table has no buffer pointer");
        Line("const aps5_table_word " + name + "_root = aps5_table_pointer(" + map + ", " + header + ", " + Arg(handle, 1) + ", " + Arg(handle, 2) + ");");
        Line("const bool " + name + "_rp = aps5_table_poisoned(" + name + "_root.code);");
        Line("aps5_table_word " + name + " = " + lookup("(" + name + "_rp ? " + header + " : " + name + "_root.code)") + ";");
        Line("if (" + name + "_rp) " + name + " = " + name + "_root;");
        return name;
    }

    std::string TableMap() {
        if (!faults || !faultBuffer) throw std::runtime_error("MSL emitter: an image table access without a fault buffer");
        if (!HasDescriptor(RuntimeAbi::Binding::ImageTableMap)) throw std::runtime_error("MSL emitter: an image table access without its map");
        tables = true;
        return "APS5_BUFFER_0_" + UseBinding(RuntimeAbi::Binding::ImageTableMap, 0u) + "(0)";
    }

    void TableFault(const IrValue& instruction, const std::string& word, const std::string& poison, const std::string& condition) {
        namespace Abi = ImageTableAbi;
        const auto state = dma ? std::string("aps5_b") : "aps5_bda{aps5_fault, 0u, aps5_fault, " + Hex(static_cast<std::uint32_t>(program.Resources().stage)) + ", 0u}";
            Line("if (" + condition + ") aps5_bda_fault(" + state + ", " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::ImageTable)) + "u, (ulong(" + word + ".hi) << 32u) | ulong(" + word + ".lo), (" + poison + ") & " + Hex(~Abi::PoisonFlag) + ", " + Pc(instruction) + ");");
    }

    std::string SamplerEntry(const IrValue& instruction, const SamplerResource& sampler, const std::string& live) {
        namespace Abi = ImageTableAbi;
        const auto map = TableMap();
        const auto name = Name(instruction) + "_ts";
        const auto word = TableWord(instruction, sampler.source, sampler.table, 1u, map, name + "w");
        const auto fault = [&](const std::string& poison, const std::string& condition) { TableFault(instruction, word, poison, live + " && " + condition); };
        const auto at = [&](const std::string& index) { return map + "[" + index + "]"; };
        fault(word + ".code", "aps5_table_poisoned(" + word + ".code)");
        Line("const bool " + name + "_sel = !aps5_table_poisoned(" + word + ".code);");
        Line("const uint " + name + "_rec = " + name + "_sel ? " + word + ".code : 0u;");
        Line("const uint " + name + "_flags = " + at(name + "_rec + " + Hex(Abi::SamplerRecordFlags)) + ";");
        Line("const uint " + name + "_element = " + at(name + "_rec + " + Hex(Abi::SamplerRecordElement)) + ";");
        Line("const bool " + name + "_rejected = " + name + "_sel && aps5_table_poisoned(" + name + "_flags);");
        fault(name + "_flags", name + "_rejected");
        Line("const bool " + name + "_in = " + name + "_element + " + Hex(Abi::SamplerEntryElements) + " <= " + at(Hex(Abi::HeaderSamplerCount)) + ";");
        fault(Hex(Abi::OutsideSnapshotPoison), name + "_sel && !" + name + "_rejected && !" + name + "_in");
        Line("const bool " + name + "_checked = " + name + "_sel && !" + name + "_rejected && " + name + "_in;");
        Line("const uint " + name + "_driver = " + at(name + "_checked ? " + at(Hex(Abi::HeaderSamplerFaults)) + " + (" + name + "_element >> 2u) : 0u") + ";");
        Line("const bool " + name + "_driver_rejected = " + name + "_checked && aps5_table_poisoned(" + name + "_driver);");
        fault(name + "_driver", name + "_driver_rejected");
        table.active = true;
        table.sampler = name + "_element";
        return "(" + name + "_checked && !" + name + "_driver_rejected)";
    }

    template <typename Emit>
    void TableModes(const IrValue& instruction, const ImageResource& base, const std::vector<ImageResource>& modes, bool runtimeKind, Emit emit, const SamplerResource* sampler = nullptr) {
        namespace Abi = ImageTableAbi;
        const auto map = TableMap();
        const auto name = Name(instruction) + "_t";
        const auto exec = Arg(instruction, instruction.ArgumentCount() - 1u);
        const auto word = TableWord(instruction, base.source, base.table, 0u, map, name + "w");
        const auto fault = [&](const std::string& poison, const std::string& condition) { TableFault(instruction, word, poison, condition); };
        const auto at = [&](const std::string& index) { return map + "[" + index + "]"; };
        fault(word + ".code", exec + " && aps5_table_poisoned(" + word + ".code)");
        if (base.tableOperation == TableOperation::Unsupported || modes.empty()) return;
        Line("const bool " + name + "_sel = " + word + ".code != " + Hex(Abi::NullCode) + " && !aps5_table_poisoned(" + word + ".code);");
        Line("const uint " + name + "_rec = " + name + "_sel ? " + word + ".code : 0u;");
        Line("const uint " + name + "_flags = " + at(name + "_rec + " + Hex(Abi::ImageRecordFlags)) + ";");
        Line("const uint " + name + "_dword3 = " + at(name + "_rec + " + Hex(Abi::ImageRecordDword3)) + ";");
        Line("const uint " + name + "_entry = " + at(name + "_rec + " + Hex(Abi::ImageRecordElement)) + ";");
        Line("const bool " + name + "_rejected = " + name + "_sel && aps5_table_poisoned(" + name + "_flags);");
        fault(name + "_flags", exec + " && " + name + "_rejected");
        Line("const bool " + name + "_in = " + name + "_entry < " + at(Hex(Abi::HeaderElementCount)) + ";");
        fault(Hex(Abi::OutsideSnapshotPoison), exec + " && " + name + "_sel && !" + name + "_rejected && !" + name + "_in");
        Line("const bool " + name + "_checked = " + name + "_sel && !" + name + "_rejected && " + name + "_in;");
        Line("const uint " + name + "_driver = " + at(name + "_checked ? " + at(Hex(Abi::HeaderElementFaults)) + " + " + name + "_entry : 0u") + ";");
        Line("const bool " + name + "_driver_rejected = " + name + "_checked && aps5_table_poisoned(" + name + "_driver);");
        fault(name + "_driver", exec + " && " + name + "_driver_rejected");
        Line("const uint " + name + "_element = " + at(Hex(Abi::HeaderElementBase)) + " + " + name + "_entry;");
        table = {true, name + "_element", name + "_dword3", {}};
        auto valid = name + "_checked && !" + name + "_driver_rejected";
        if (sampler != nullptr) valid += " && " + SamplerEntry(instruction, *sampler, exec + " && " + name + "_sel");
        Line("switch (" + valid + " ? ((" + name + "_flags >> " + Decimal(Abi::ModeShift) + "u) & " + Hex(Abi::ModeMask) + ") : 0xffffffffu) {");
        for (std::uint32_t index = 0u; index < modes.size(); ++index) {
            if (RdnaImageDimensionInfoFor(modes[index].dimension).multisampled != 0u) continue;
            if (runtimeKind && ResourceMaterializer::FlatImageMode(modes, index) != index) continue;
            Line("case " + Hex(index) + ": {");
            ++indent;
            emit(modes[index]);
            Line("break;");
            --indent;
            Line("}");
        }
        Line("default: break;");
        Line("}");
        table = {};
    }

    void ImageRead(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        const auto& images = program.Info().images;
        if (memory.resource >= images.size()) throw std::runtime_error("MSL emitter: an image read names no image");
        const auto& base = images[memory.resource];
        const bool tabled = base.table != NoTable;
        if (memory.dataBits != 32u && memory.dataBits != 16u) throw std::runtime_error("MSL emitter: an image read is neither 16-bit nor 32-bit");
        const IrValue* address = instruction.Argument(1)->Resolve();
        if (address->Opcode() != IrOpcode::MakeImageAddress) throw std::runtime_error("MSL emitter: an image address was not constructed by MakeImageAddress");
        const auto modes = tabled ? program.Info().runtimeImageModes.at(memory.resource) : ResourceMaterializer::RuntimeImageModes(base);
        if (modes.empty() && !tabled) throw MslNotYet("image without runtime modes");
        const bool runtimeKind = program.Metadata().bindings.ImageKindSlot(memory.resource).has_value();
        Line(Declare(instruction) + " = uint4(0);");
        if (tabled) return TableModes(instruction, base, modes, runtimeKind, [&](const ImageResource& mode) { ReadImageMode(instruction, memory, *address, mode); });
        if (modes.size() == 1u) return ReadImageMode(instruction, memory, *address, modes.front());
        const auto selector = PipelineSpecialization::ImageBase + memory.resource * PipelineSpecialization::ImageWords;
        dispatchSpecs.emplace(selector, 0u);
        Line("switch (" + Spec(selector) + ") {");
        for (std::uint32_t index = 0u; index < modes.size(); ++index) {
            if (runtimeKind && ResourceMaterializer::FlatImageMode(modes, index) != index) continue;
            Line("case " + Hex(index) + ": {");
            ++indent;
            ReadImageMode(instruction, memory, *address, modes[index]);
            Line("break;");
            --indent;
            Line("}");
        }
        Line("default: break;");
        Line("}");
    }

    void ImageQueryDimensions(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        const auto& images = program.Info().images;
        if (memory.resource >= images.size()) throw std::runtime_error("MSL emitter: an image query names no image");
        const auto& base = images[memory.resource];
        const bool tabled = base.table != NoTable;
        const IrValue* address = instruction.Argument(1)->Resolve();
        if (address->Opcode() != IrOpcode::MakeImageAddress) throw std::runtime_error("MSL emitter: an image address was not constructed by MakeImageAddress");
        const auto modes = tabled ? program.Info().runtimeImageModes.at(memory.resource) : ResourceMaterializer::RuntimeImageModes(base);
        if (modes.empty() && !tabled) throw MslNotYet("image without runtime modes");
        const bool runtimeKind = program.Metadata().bindings.ImageKindSlot(memory.resource).has_value();
        Line(Declare(instruction) + " = uint4(0);");
        if (tabled) return TableModes(instruction, base, modes, runtimeKind, [&](const ImageResource& mode) { QueryImageMode(instruction, memory, *address, mode); });
        if (modes.size() == 1u) return QueryImageMode(instruction, memory, *address, modes.front());
        const auto selector = PipelineSpecialization::ImageBase + memory.resource * PipelineSpecialization::ImageWords;
        dispatchSpecs.emplace(selector, 0u);
        Line("switch (" + Spec(selector) + ") {");
        for (std::uint32_t index = 0u; index < modes.size(); ++index) {
            if (runtimeKind && ResourceMaterializer::FlatImageMode(modes, index) != index) continue;
            Line("case " + Hex(index) + ": {");
            ++indent;
            QueryImageMode(instruction, memory, *address, modes[index]);
            Line("break;");
            --indent;
            Line("}");
        }
        Line("default: break;");
        Line("}");
    }

    void ImageQueryLod(const IrValue& instruction) {
        if (!pixelStage) throw MslNotYet("LOD query outside a pixel function");
        const auto& memory = Memory(instruction);
        const auto& images = program.Info().images;
        const auto& samplers = program.Info().samplers;
        if (memory.resource >= images.size() || memory.sampler >= samplers.size()) throw std::runtime_error("MSL emitter: an LOD query names no image or sampler");
        const auto& base = images[memory.resource];
        const bool tabled = base.table != NoTable;
        if (samplers[memory.sampler].table != NoTable) throw MslNotYet("LOD query through a sampler table");
        const IrValue* address = instruction.Argument(2)->Resolve();
        if (address->Opcode() != IrOpcode::MakeImageAddress) throw std::runtime_error("MSL emitter: an image address was not constructed by MakeImageAddress");
        if (program.Metadata().bindings.ImageKindSlot(memory.resource).has_value()) throw MslNotYet("LOD query of an image whose kind is chosen at run time");
        const auto modes = tabled ? program.Info().runtimeImageModes.at(memory.resource) : ResourceMaterializer::RuntimeImageModes(base);
        if (modes.empty() && !tabled) throw MslNotYet("image without runtime modes");
        Line(Declare(instruction) + " = uint4(0);");
        if (tabled) return TableModes(instruction, base, modes, false, [&](const ImageResource& mode) { QueryLodMode(instruction, memory, *address, mode); });
        if (modes.size() == 1u) return QueryLodMode(instruction, memory, *address, modes.front());
        const auto selector = PipelineSpecialization::ImageBase + memory.resource * PipelineSpecialization::ImageWords;
        dispatchSpecs.emplace(selector, 0u);
        Line("switch (" + Spec(selector) + ") {");
        for (std::uint32_t index = 0u; index < modes.size(); ++index) {
            Line("case " + Hex(index) + ": {");
            ++indent;
            QueryLodMode(instruction, memory, *address, modes[index]);
            Line("break;");
            --indent;
            Line("}");
        }
        Line("default: break;");
        Line("}");
    }

    void QueryLodMode(const IrValue& instruction, const MemoryInfo& encodedMemory, const IrValue& address, const ImageResource& image) {
        const auto memory = GuestImageMemory(encodedMemory, image);
        const auto& info = RdnaImageDimensionInfoFor(image.dimension);
        const auto& addressed = RdnaImageDimensionInfoFor(memory.imageDimension);
        if (image.resourceClass != ImageResourceClass::Sampled || info.multisampled != 0u) throw MslNotYet("LOD query of a storage or multisampled image");
        if (image.layerRows) throw MslNotYet("LOD query of a 1D array laid out as rows");
        if (image.conversionFormat != IrBufferFormat::Invalid) {
            const auto type = GetImageFormatInfo(image.conversionFormat).type;
            if (type == FormatComponentType::Unorm || type == FormatComponentType::Float) throw MslNotYet("LOD query of a converted image");
        }
        const auto name = Name(instruction);
        const auto texture = Texture(image, memory.resource);
        const bool point = image.numericClass == IrTextureNumericClass::Uint || image.numericClass == IrTextureNumericClass::Sint || image.conversionFormat != IrBufferFormat::Invalid || image.depthBits;
        const auto sampler = Sampler(memory.sampler, image, point);
        const bool line = info.spatialComponents == 1u || (image.depthCompare && (image.remappedDepth1D || addressed.spatialComponents == 1u));
        const auto coordinate = line ? "float2(" + SampleCoord(address, memory, 0u, 1u, addressed.spatialComponents) + ", 0.5f)" : SampleCoord(address, memory, 0u, info.spatialComponents, addressed.spatialComponents, image.cube ? &image : nullptr, texture);
        Line("const float " + name + "_clamped = " + texture + ".calculate_clamped_lod(" + sampler + ", " + coordinate + ");");
        Line("const float " + name + "_unclamped = " + texture + ".calculate_unclamped_lod(" + sampler + ", " + coordinate + ");");
        Line(name + " = uint4(as_type<uint>(" + name + "_clamped), as_type<uint>(" + name + "_unclamped), 0u, 0u);");
    }

    void QueryImageMode(const IrValue& instruction, const MemoryInfo& memory, const IrValue& address, const ImageResource& image) {
        const auto& info = RdnaImageDimensionInfoFor(image.dimension);
        if (info.multisampled != 0u && image.resourceClass != ImageResourceClass::Sampled) throw MslNotYet("dimension query of a multisampled storage image");
        if (image.cube) throw MslNotYet("dimension query of a cube image");
        if (image.layerRows) throw MslNotYet("dimension query of a 1D array laid out as rows");
        const auto texture = Texture(image, memory.resource);
        const auto name = Name(instruction);
        if (info.multisampled != 0u) {
            const bool layers = image.dimension == RdnaImageDimension::Dim2DMsaaArray && memory.imageDimension != RdnaImageDimension::Dim1D && memory.imageDimension != RdnaImageDimension::Dim2D && memory.imageDimension != RdnaImageDimension::Dim2DMsaa;
            return Line(name + " = uint4(" + texture + ".get_width(), " + texture + ".get_height(), " + (layers ? texture + ".get_array_size()" : std::string("0u")) + ", 1u);");
        }
        const auto levels = name + "_levels";
        const auto lod = name + "_lod";
        Line("const uint " + levels + " = " + texture + ".get_num_mip_levels();");
        Line("const uint " + lod + "_in = " + ImageAddressComponent(address, memory, 0u) + ";");
        Line("const bool " + lod + "_ok = " + lod + "_in < " + levels + ";");
        Line("const uint " + lod + " = " + lod + "_ok ? " + lod + "_in : 0u;");
        std::string size[3] = {"0u", "0u", "0u"};
        switch (image.dimension) {
        case RdnaImageDimension::Dim1D: size[0] = texture + ".get_width(" + lod + ")"; break;
        case RdnaImageDimension::Dim1DArray: size[0] = texture + ".get_width(" + lod + ")"; size[1] = texture + ".get_array_size()"; break;
        case RdnaImageDimension::Dim2D: size[0] = texture + ".get_width(" + lod + ")"; size[1] = texture + ".get_height(" + lod + ")"; break;
        case RdnaImageDimension::Dim2DArray: size[0] = texture + ".get_width(" + lod + ")"; size[1] = texture + ".get_height(" + lod + ")"; size[2] = texture + ".get_array_size()"; break;
        case RdnaImageDimension::Dim3D: size[0] = texture + ".get_width(" + lod + ")"; size[1] = texture + ".get_height(" + lod + ")"; size[2] = texture + ".get_depth(" + lod + ")"; break;
        default: throw MslNotYet("image dimension");
        }
        if (memory.imageDimension == RdnaImageDimension::Dim3D && image.dimension == RdnaImageDimension::Dim2D) size[2] = "1u";
        const auto requested = memory.imageDimension;
        if ((requested == RdnaImageDimension::Dim1D || requested == RdnaImageDimension::Dim2D || requested == RdnaImageDimension::Dim2DMsaa) && image.dimension != RdnaImageDimension::Dim3D) size[2] = "0u";
        for (auto& value : size) value = "(" + lod + "_ok ? " + value + " : 0u)";
        Line(name + " = uint4(" + size[0] + ", " + size[1] + ", " + size[2] + ", " + levels + ");");
    }

    static BufferFormatInfo PackedFormat(const ImageResource& image) {
        if (image.packedFormat == IrBufferFormat::Invalid || image.depthBits || image.conversionFormat != IrBufferFormat::Invalid) throw std::runtime_error("MSL emitter: accesses packed texels of an image without a packed format");
        const auto info = GetImageFormatInfo(image.packedFormat);
        if (info.packedBitfield) throw std::runtime_error("MSL emitter: accesses packed texels of a bitfield format");
        return info;
    }

    static std::uint32_t TexelBits(const BufferFormatInfo& info) {
        std::uint32_t bits = 0;
        for (std::uint32_t component = 0; component < info.componentCount; ++component) bits += info.componentBits[component];
        return bits;
    }

    static std::string PackedTexel(const MemoryInfo& memory, const ImageResource& image, const std::string& texel) {
        const auto info = PackedFormat(image);
        std::string words[4] = {"0u", "0u", "0u", "0u"};
        std::uint32_t position = 0;
        for (std::uint32_t component = 0; component < info.componentCount; ++component) {
            const auto bits = info.componentBits[component];
            const bool exact = info.type == FormatComponentType::Uint || info.type == FormatComponentType::Sint || (info.type == FormatComponentType::Unorm && bits <= 16u) || (info.type == FormatComponentType::Float && bits == 32u);
            if (!exact) throw std::runtime_error("MSL emitter: reads packed texels of a format whose bits are not recoverable from the view");
            const auto scalar = texel + "[" + Decimal(component) + "]";
            auto value = info.type == FormatComponentType::Unorm ? "uint(" + scalar + " * " + FloatLiteral(static_cast<float>((1u << bits) - 1u)) + " + 0.5f)" : image.numericClass == IrTextureNumericClass::Uint ? scalar : "as_type<uint>(" + scalar + ")";
            if (bits < 32u) value = "(" + value + " & " + Hex((1u << bits) - 1u) + ")";
            if (position % 32u != 0u) value = "(" + value + " << " + Decimal(position % 32u) + "u)";
            auto& word = words[position / 32u];
            word = word == "0u" ? value : "(" + word + " | " + value + ")";
            position += bits;
        }
        if (memory.dataSigned && position < 32u) words[0] = "as_type<uint>(as_type<int>(" + words[0] + " << " + Decimal(32u - position) + "u) >> " + Decimal(32u - position) + ")";
        return "uint4(" + words[0] + ", " + words[1] + ", " + words[2] + ", " + words[3] + ")";
    }

    void LevelExtent(const std::string& name, const std::string& texture, const std::string& level) {
        Line("const uint " + name + "_w = max(" + texture + ".get_width() >> " + level + ", 1u);");
        Line("const uint " + name + "_h = max(" + texture + ".get_height() >> " + level + ", 1u);");
    }

    void ReadImageElements(const IrValue& instruction, const MemoryInfo& memory, const IrValue& address, const ImageResource& image) {
        const auto elements = memory.imageByElements;
        const bool packed = memory.imagePacked;
        const auto components = packed ? 1u : memory.dataDwords / elements;
        if (image.dimension != RdnaImageDimension::Dim2D || components == 0u || (packed ? memory.dataDwords != 1u : components * elements != memory.dataDwords) || memory.dataBits != 32u) throw std::runtime_error("MSL emitter: a MIMG BY2/BY4 load outside the measured 2D, 32-bit data subset");
        const auto texelBits = packed ? TexelBits(PackedFormat(image)) : 0u;
        if (texelBits * elements > 32u) throw std::runtime_error("MSL emitter: a MIMG PCK2/PCK4 load whose elements do not fit one dword");
        std::string level = "0u";
        if (memory.imageHasMip) {
            const auto component = RdnaImageDimensionInfoFor(memory.imageDimension).coordinateComponents;
            if (memory.imageAddressComponents <= component) throw std::runtime_error("MSL emitter: an image address has no mip level component");
            level = ImageAddressComponent(address, memory, component);
        }
        const auto texture = Texture(image, memory.resource);
        const auto fenced = image.resourceClass == ImageResourceClass::Storage ? "aps5_fenced(" + texture + ")" : texture;
        const auto name = Name(instruction);
        Line("if (" + Arg(instruction, 2) + ") {");
        ++indent;
        Line("const uint " + name + "_x = " + ImageAddressComponent(address, memory, 0u) + ";");
        Line("const uint " + name + "_y = " + ImageAddressComponent(address, memory, 1u) + ";");
        Line("const uint " + name + "_level = " + level + ";");
        Line("if (" + name + "_level < " + texture + ".get_num_mip_levels()) {");
        ++indent;
        LevelExtent(name, texture, name + "_level");
        Line("if (" + name + "_x < " + name + "_w && " + name + "_w - " + name + "_x >= " + Decimal(elements) + "u && " + name + "_y < " + name + "_h) {");
        ++indent;
        std::string words[4] = {"0u", "0u", "0u", "0u"};
        for (std::uint32_t element = 0; element < elements; ++element) {
            const auto texel = name + "_e" + Decimal(element);
            Line("const " + VectorTypeOf(image.numericClass) + " " + texel + " = " + fenced + ".read(uint2((" + name + "_x & " + Hex(~(elements - 1u)) + ") + " + Decimal(element) + "u, " + name + "_y), " + name + "_level);");
            if (packed) {
                const auto shift = element * texelBits;
                const auto bits = "(" + PackedTexel(memory, image, texel) + ".x & " + Hex(texelBits == 32u ? 0xffffffffu : (1u << texelBits) - 1u) + ")";
                words[0] = "(" + words[0] + " | " + (shift == 0u ? bits : "(" + bits + " << " + Decimal(shift) + "u)") + ")";
                continue;
            }
            Line("const uint4 " + texel + "_loaded = " + LoadedTexel(memory, image, texel) + ";");
            for (std::uint32_t component = 0; component < components; ++component) words[element * components + component] = texel + "_loaded[" + Decimal(component) + "]";
        }
        Line(name + " = uint4(" + words[0] + ", " + words[1] + ", " + words[2] + ", " + words[3] + ");");
        for (std::uint32_t scope = 0; scope < 3u; ++scope) {
            --indent;
            Line("}");
        }
    }

    void ReadImageMode(const IrValue& instruction, const MemoryInfo& encodedMemory, const IrValue& address, const ImageResource& image) {
        const auto memory = GuestImageMemory(encodedMemory, image);
        if (memory.imageByElements != 0u) return ReadImageElements(instruction, memory, address, image);
        const auto& info = RdnaImageDimensionInfoFor(image.dimension);
        const auto& addressed = RdnaImageDimensionInfoFor(memory.imageDimension);
        if (info.multisampled != 0u && image.resourceClass != ImageResourceClass::Sampled) throw MslNotYet("multisampled storage image read");
        if (info.multisampled != 0u && (addressed.multisampled == 0u || memory.imageAddressComponents <= addressed.coordinateComponents)) throw std::runtime_error("MSL emitter: a multisampled image read has no sample index");
        const auto component = [&](std::uint32_t index) { return ImageAddressComponent(address, memory, index); };
        std::string lod = "0u";
        if (memory.imageHasMip) {
            if (memory.imageAddressComponents <= addressed.coordinateComponents) throw std::runtime_error("MSL emitter: an image address has no mip level component");
            lod = component(addressed.coordinateComponents);
        }
        const auto texture = Texture(image, memory.resource);
        auto condition = Arg(instruction, 2);
        if (memory.imageHasMip) condition = "(" + condition + " && " + lod + " < " + texture + ".get_num_mip_levels())";
        if (memory.imageDimension == RdnaImageDimension::Dim3D && (image.dimension == RdnaImageDimension::Dim2D || image.dimension == RdnaImageDimension::Dim1D)) condition = "(" + condition + " && " + component(2u) + " == 0u)";
        const bool layered = memory.imageDimension == RdnaImageDimension::Dim1DArray || memory.imageDimension == RdnaImageDimension::Dim2DArray;
        if (layered && !GcnGuestShaders() && !image.layerRows && (image.dimension == RdnaImageDimension::Dim2D || image.dimension == RdnaImageDimension::Dim1D)) condition = "(" + condition + " && " + component(addressed.coordinateComponents - 1u) + " == 0u)";
        if (memory.imageDimension == RdnaImageDimension::Dim2DArray && image.dimension == RdnaImageDimension::Dim3D) condition = "(" + condition + " && " + component(2u) + " < " + texture + ".get_depth(" + lod + "))";
        const auto encoded = std::min(info.coordinateComponents, addressed.coordinateComponents);
        if (memory.imageAddressComponents < encoded) throw std::runtime_error("MSL emitter: an image address has too few coordinate components");
        const auto coordinate = [&](std::uint32_t index) { return index < encoded ? component(index) : std::string("0u"); };
        std::string read;
        switch (image.dimension) {
        case RdnaImageDimension::Dim1D: read = texture + ".read(uint2(" + coordinate(0u) + ", 0u), " + lod + ")"; break;
        case RdnaImageDimension::Dim1DArray: read = texture + ".read(uint2(" + coordinate(0u) + ", 0u), " + coordinate(1u) + ", " + lod + ")"; break;
        case RdnaImageDimension::Dim2D: read = texture + ".read(uint2(" + coordinate(0u) + ", " + coordinate(1u) + "), " + lod + ")"; break;
        case RdnaImageDimension::Dim2DArray: read = texture + ".read(uint2(" + coordinate(0u) + ", " + coordinate(1u) + "), " + coordinate(2u) + ", " + lod + ")"; break;
        case RdnaImageDimension::Dim3D: read = texture + ".read(uint3(" + coordinate(0u) + ", " + coordinate(1u) + ", " + coordinate(2u) + "), " + lod + ")"; break;
        case RdnaImageDimension::Dim2DMsaa: read = texture + ".read(uint2(" + coordinate(0u) + ", " + coordinate(1u) + "), " + component(addressed.coordinateComponents) + ")"; break;
        case RdnaImageDimension::Dim2DMsaaArray: read = texture + ".read(uint2(" + coordinate(0u) + ", " + coordinate(1u) + "), " + coordinate(2u) + ", " + component(addressed.coordinateComponents) + ")"; break;
        default: throw MslNotYet("image dimension");
        }
        if (image.resourceClass == ImageResourceClass::Storage) read = "aps5_fenced(" + texture + ")" + read.substr(texture.size());
        const auto name = Name(instruction);
        const auto texel = name + "_texel";
        const auto& shaderInfo = program.Info();
        std::uint32_t aliasImage = NoTable;
        std::vector<std::uint32_t> aliasModes;
        if (!memory.imagePacked && image.table == NoTable && !memory.imageHasMip && memory.imageDimension == image.dimension && std::ranges::find(target.supportedCapabilities, DeviceFeature::StorageImageReadWithoutFormat) != target.supportedCapabilities.end()) {
            aliasImage = ResourceMaterializer::StorageReadImage(shaderInfo, memory.resource);
            if (aliasImage != NoTable && aliasImage < shaderInfo.runtimeImageModes.size()) {
                const auto& aliasRuntime = shaderInfo.runtimeImageModes[aliasImage];
                for (std::uint32_t index = 0u; index < aliasRuntime.size(); ++index) {
                    if (ResourceMaterializer::StorageReadCandidate(aliasRuntime[index], image)) aliasModes.push_back(index);
                }
            }
        }
        Line("if (" + condition + ") {");
        ++indent;
        Line(std::string(aliasModes.empty() ? "const " : "") + VectorTypeOf(image.numericClass) + " " + texel + " = " + read + ";");
        if (!aliasModes.empty()) {
            const auto selector = PipelineSpecialization::StorageReadBase + memory.resource;
            dispatchSpecs.emplace(selector, 0u);
            const auto& aliasRuntime = shaderInfo.runtimeImageModes[aliasImage];
            for (const auto mode : aliasModes) {
                Line("if (" + Spec(selector) + " == " + Hex(mode + 1u) + ") {");
                ++indent;
                StorageAliasTexel(aliasRuntime[mode], aliasImage, image.numericClass, texel, name + "_alias" + Decimal(mode), coordinate);
                --indent;
                Line("}");
            }
        }
        const auto loaded = memory.imagePacked ? PackedTexel(memory, image, texel) : memory.dataBits == 16u ? D16Texel(memory, image, texel) : LoadedTexel(memory, image, texel);
        Line(name + " = " + loaded + ";");
        --indent;
        Line("}");
    }

    template <typename Coordinate>
    void StorageAliasTexel(const ImageResource& mode, std::uint32_t resource, IrTextureNumericClass numericClass, const std::string& texel, const std::string& name, Coordinate coordinate) {
        const auto texture = Texture(mode, resource);
        std::string read;
        switch (mode.dimension) {
        case RdnaImageDimension::Dim1D: read = texture + ".read(uint2(" + coordinate(0u) + ", 0u))"; break;
        case RdnaImageDimension::Dim1DArray: read = texture + ".read(uint2(" + coordinate(0u) + ", 0u), " + coordinate(1u) + ")"; break;
        case RdnaImageDimension::Dim2D: read = texture + ".read(uint2(" + coordinate(0u) + ", " + coordinate(1u) + "))"; break;
        case RdnaImageDimension::Dim2DArray: read = texture + ".read(uint2(" + coordinate(0u) + ", " + coordinate(1u) + "), " + coordinate(2u) + ")"; break;
        case RdnaImageDimension::Dim3D: read = texture + ".read(uint3(" + coordinate(0u) + ", " + coordinate(1u) + ", " + coordinate(2u) + "))"; break;
        default: throw std::runtime_error("MSL emitter: a storage alias read has no plain dimension");
        }
        read = "aps5_fenced(" + texture + ")" + read.substr(texture.size());
        if (mode.conversionFormat == IrBufferFormat::Invalid || GetImageFormatInfo(mode.conversionFormat).packedBitfield) {
            if (mode.numericClass != numericClass) throw std::runtime_error("MSL emitter: a raw storage alias read changes the numeric class");
            Line(texel + " = " + read + ";");
            return;
        }
        if (mode.numericClass != IrTextureNumericClass::Uint) throw std::runtime_error("MSL emitter: a converted storage alias is not uint");
        const auto format = GetFormatInfo(mode.conversionFormat);
        const bool sint = numericClass == IrTextureNumericClass::Sint;
        if (!sint && numericClass != IrTextureNumericClass::Float) throw std::runtime_error("MSL emitter: a converted storage alias read is neither sint nor float");
        Line("const uint4 " + name + " = " + read + ";");
        static constexpr const char* channels = "xyzw";
        std::string components[4];
        for (std::uint32_t component = 0u; component < 4u; ++component) {
            if (component >= format.componentCount) {
                components[component] = sint ? (component == 3u ? "1" : "0") : (component == 3u ? "1.0f" : "0.0f");
                continue;
            }
            const auto word = name + "." + channels[component];
            if (sint) {
                const auto bits = format.componentBits[component];
                components[component] = bits >= 32u ? "as_type<int>(" + word + ")" : "((as_type<int>(" + word + ") << " + Decimal(32u - bits) + ") >> " + Decimal(32u - bits) + ")";
                continue;
            }
            components[component] = "((" + word + " & 0x7c00u) == 0x7c00u ? as_type<float>(((" + word + " & 0x8000u) << 16u) | 0x7f800000u | ((" + word + " & 0x3ffu) << 13u)) : float(as_type<half>(ushort(" + word + "))))";
        }
        Line(texel + " = " + VectorTypeOf(numericClass) + "(" + components[0] + ", " + components[1] + ", " + components[2] + ", " + components[3] + ");");
    }

    static std::string VectorTypeOf(IrTextureNumericClass numericClass) {
        switch (numericClass) {
        case IrTextureNumericClass::Float: return "float4";
        case IrTextureNumericClass::Uint: return "uint4";
        case IrTextureNumericClass::Sint: return "int4";
        default: throw std::runtime_error("MSL emitter: an image has no numeric class");
        }
    }

    std::string UnpackedTexel(const MemoryInfo& memory, const ImageResource& image, const std::string& texel) {
        auto unpacked = texel;
        const auto numericClass = image.numericClass;
        if (image.srgbDecode) {
            if (numericClass != IrTextureNumericClass::Float) throw std::runtime_error("MSL emitter: an sRGB-decoded image is not float");
            unpacked = "aps5_srgb_decode(" + texel + ")";
        } else if (image.conversionFormat == FmaskExpansion) {
            if (numericClass != IrTextureNumericClass::Uint) throw std::runtime_error("MSL emitter: an FMASK image is not uint");
            const auto format = PipelineSpecialization::FmaskFormatBase + memory.resource;
            dispatchSpecs.emplace(format, 0u);
            unpacked = "aps5_fmask_expand(" + texel + ", " + Spec(format) + ", uint4(" + ImageSwizzle(memory.resource, 0u) + ", " + ImageSwizzle(memory.resource, 1u) + ", " + ImageSwizzle(memory.resource, 2u) + ", " + ImageSwizzle(memory.resource, 3u) + "))";
        } else if (image.conversionFormat != IrBufferFormat::Invalid) {
            if (numericClass != IrTextureNumericClass::Uint) throw std::runtime_error("MSL emitter: a converted image is not uint");
            unpacked = ConvertedTexel(memory, image, texel);
        }
        if (unpacked != texel) {
            Line("const " + std::string(image.srgbDecode ? "float4 " : "uint4 ") + texel + "_unpacked = " + unpacked + ";");
            unpacked = texel + "_unpacked";
        }
        return unpacked;
    }

    std::string D16Texel(const MemoryInfo& memory, const ImageResource& image, const std::string& texel, bool gather = false) {
        if (image.depthBits) throw std::runtime_error("MSL emitter: reads the bits of a depth plane as 16-bit results");
        if (memory.dataDwords > 4u) throw std::runtime_error("MSL emitter: more than four packed image result dwords");
        auto vector = UnpackedTexel(memory, image, texel);
        auto valueClass = image.srgbDecode ? IrTextureNumericClass::Float : image.numericClass;
        if (!image.srgbDecode && image.conversionFormat != FmaskExpansion && image.conversionFormat != IrBufferFormat::Invalid) {
            const auto info = GetImageFormatInfo(image.conversionFormat);
            if (info.type == FormatComponentType::Unorm || info.type == FormatComponentType::Float) {
                vector = "as_type<float4>(" + vector + ")";
                valueClass = IrTextureNumericClass::Float;
            }
        }
        const auto dmask = memory.dmask != 0u ? memory.dmask : 1u;
        const auto scalar = [&](std::uint32_t index) -> std::string {
            if (index >= memory.componentCount) return valueClass == IrTextureNumericClass::Float ? "0.0f" : valueClass == IrTextureNumericClass::Sint ? "0" : "0u";
            if (gather) return vector + "[" + Decimal(index) + "]";
            std::uint32_t component = 0;
            for (std::uint32_t seen = 0; component < 4u; ++component) {
                if (((dmask >> component) & 1u) != 0u && seen++ == index) break;
            }
            if (component == 4u) throw std::runtime_error("MSL emitter: image dmask has fewer components than requested");
            return vector + "[" + Decimal(component) + "]";
        };
        std::string towardZero = "false";
        if (valueClass == IrTextureNumericClass::Float && image.table == NoTable) {
            const auto id = PipelineSpecialization::D16TowardZeroBase + memory.resource;
            dispatchSpecs.emplace(id, 0u);
            towardZero = "(" + Spec(id) + " != 0u)";
        }
        const auto half = [&](const std::string& value) -> std::string {
            switch (valueClass) {
            case IrTextureNumericClass::Uint: return "min(" + value + ", 0xffffu)";
            case IrTextureNumericClass::Sint: return "(as_type<uint>(clamp(" + value + ", -32768, 32767)) & 0xffffu)";
            case IrTextureNumericClass::Float: return "aps5_d16_float(" + value + ", " + towardZero + ")";
            default: throw std::runtime_error("MSL emitter: an image has no numeric class");
            }
        };
        std::string words[4] = {"0u", "0u", "0u", "0u"};
        for (std::uint32_t word = 0; word < memory.dataDwords; ++word) {
            words[word] = "(" + half(scalar(word * 2u)) + " | (" + half(scalar(word * 2u + 1u)) + " << 16u))";
        }
        return "uint4(" + words[0] + ", " + words[1] + ", " + words[2] + ", " + words[3] + ")";
    }

    std::string LoadedTexel(const MemoryInfo& memory, const ImageResource& image, const std::string& texel) {
        const auto unpacked = UnpackedTexel(memory, image, texel);
        const auto numericClass = image.numericClass;
        std::string components[4];
        for (std::uint32_t index = 0u; index < 4u; ++index) {
            const auto scalar = unpacked + "[" + Decimal(index) + "]";
            if (image.depthUnorm16) {
                if (numericClass != IrTextureNumericClass::Float) throw std::runtime_error("MSL emitter: a 16-bit depth image is not float");
                components[index] = "uint(" + scalar + " * 65535.0f + 0.5f)";
            } else {
                components[index] = numericClass == IrTextureNumericClass::Uint ? scalar : "as_type<uint>(" + scalar + ")";
            }
            if (image.depthBits) {
                const auto selector = ImageSwizzle(memory.resource, index);
                components[index] = "(" + selector + " == 4u ? " + components[index] + " : ((" + selector + " == 1u || " + selector + " == 7u) ? 1u : 0u))";
            }
        }
        return "uint4(" + components[0] + ", " + components[1] + ", " + components[2] + ", " + components[3] + ")";
    }

    std::string ConvertedTexel(const MemoryInfo& memory, const ImageResource& image, const std::string& texel) {
        const auto info = GetImageFormatInfo(image.conversionFormat);
        if ((info.type != FormatComponentType::Uint && info.type != FormatComponentType::Unorm && info.type != FormatComponentType::Float) || !info.packedBitfield || (info.byteSize != 2u && info.byteSize != 4u) || info.componentCount == 0u || info.componentCount > 4u) throw std::runtime_error("MSL emitter: an image conversion format is not a packed 16-bit or 32-bit unsigned integer, unorm or float format");
        const bool unorm = info.type == FormatComponentType::Unorm || info.type == FormatComponentType::Float;
        if (unorm) {
            for (std::uint32_t component = 0; component < 4u; component++) {
                const auto selector = (image.shaderSwizzle >> (component * 3u)) & 7u;
                if (selector >= 4u && selector - 4u >= info.componentCount && info.byteSize != 2u) throw std::runtime_error("MSL emitter: a converted image read selects a channel the format does not have");
            }
        }
        std::string components[4];
        for (std::uint32_t component = 0; component < info.componentCount; component++) {
            const auto raw = "extract_bits(" + texel + ".x, " + Hex(info.componentBitOffset[component]) + ", " + Hex(info.componentBits[component]) + ")";
            components[component] = unorm ? NormalizedComponent(info, component, raw) : raw;
        }
        for (std::uint32_t component = info.componentCount; component < 4u; component++) components[component] = components[component % info.componentCount];
        const auto one = Hex(info.type == FormatComponentType::Uint || info.type == FormatComponentType::Sint ? 1u : 0x3f800000u);
        const auto all = "uint4(" + components[0] + ", " + components[1] + ", " + components[2] + ", " + components[3] + ")";
        const auto selectors = "uint4(" + ImageSwizzle(memory.resource, 0u) + ", " + ImageSwizzle(memory.resource, 1u) + ", " + ImageSwizzle(memory.resource, 2u) + ", " + ImageSwizzle(memory.resource, 3u) + ")";
        return "aps5_swizzle_texel(" + selectors + ", " + all + ", " + one + ")";
    }

    static std::string FloatLiteral(float value) {
        return "as_type<float>(" + Hex(std::bit_cast<std::uint32_t>(value)) + ")";
    }

    std::string NormalizedComponent(const BufferFormatInfo& info, std::uint32_t component, const std::string& raw) const {
        const auto bits = info.componentBits[component];
        if (info.format == IrBufferFormat::Format6E4Float) return component < 3u ? "aps5_ufloat6e4_bits(" + raw + ", " + FloatLiteral(std::ldexp(1.0f, 1 - 7 - 6)) + ")" : "aps5_unorm_bits(" + raw + ", " + Hex(bits) + ")";
        switch (info.type) {
        case FormatComponentType::Uint:
        case FormatComponentType::Sint: return raw;
        case FormatComponentType::Unorm: return "aps5_unorm_bits(" + raw + ", " + Hex(bits) + ")";
        case FormatComponentType::Float: {
            if (bits == 32u) return raw;
            if (bits == 16u) throw MslNotYet("16-bit float image component");
            const auto mantissaBits = bits == 11u ? 6u : 5u;
            return "aps5_ufloat_bits(" + raw + ", " + Hex(mantissaBits) + ", " + FloatLiteral(std::ldexp(1.0f, 1 - 15 - static_cast<int>(mantissaBits))) + ")";
        }
        default: throw MslNotYet("image conversion component type");
        }
    }

    std::string StorePrelude() const {
        std::string text = R"(static inline uint aps5_norm_store(uint bits, uint maximum, bool signedFormat) {
    const float value = as_type<float>(bits);
    const float magnitude = as_type<float>(bits & 0x7fffffffu);
    const uint exponent = (bits >> 23u) & 0xffu;
    const bool denormal = exponent == 0u;
    const uint mantissa = (bits & 0x7fffffu) | (denormal ? 0u : 0x800000u);
    const uint shift = denormal ? 149u : 150u - exponent;
    const uint extra = shift - 24u;
    const uint low = mantissa * maximum;
    const uint high = mulhi(mantissa, maximum);
    const uint integer = (low >> 24u) | (high << 8u);
    const uint fraction = low & 0xffffffu;
    const uint fixed = (integer << 16u) | (fraction >> 8u);
    const bool sticky = (fraction & 0xffu) != 0u;
    const uint safeExtra = min(extra, 16u);
    const uint quotient = (fixed >> 16u) >> safeExtra;
    const uint remainder = fixed - ((quotient << 16u) << safeExtra);
    const uint halfway = (1u << 15u) << safeExtra;
    const bool odd = (quotient & 1u) != 0u;
    const bool tie = remainder == halfway && (sticky || odd);
    const bool up = remainder > halfway || tie;
    const uint rounded = quotient + (up ? 1u : 0u);
    uint result = extra > 16u ? 0u : rounded;
    result = magnitude >= 1.0f ? maximum : result;
    result = (signedFormat ? magnitude : value) > 0.0f ? result : 0u;
    if (!signedFormat) return result;
    return (bits & 0x80000000u) != 0u ? 0u - result : result;
}
static inline uint aps5_two_bit_snorm_store(uint bits) {
    const float value = as_type<float>(bits);
    const float magnitude = as_type<float>(bits & 0x7fffffffu);
    return magnitude >= 0.5f ? (value < 0.0f ? 3u : 1u) : 0u;
}
static inline uint aps5_small_float_rtz(uint bits, uint mantissaBits, bool signedFormat) {
    const uint infinity = 0x1fu << mantissaBits;
    const bool negative = (bits & 0x80000000u) != 0u;
    const uint sign = signedFormat ? (negative ? (1u << (5u + mantissaBits)) : 0u) : 0u;
    const uint exponent = (bits >> 23u) & 0xffu;
    const uint mantissa = bits & 0x7fffffu;
    const uint top = mantissa >> (23u - mantissaBits);
    const bool lostPayload = top == 0u && mantissa != 0u;
    const uint special = infinity | (lostPayload ? 1u : top);
    const int biased = int(exponent) - 112;
    const uint biasedU = as_type<uint>(biased);
    const uint normal = (biasedU << mantissaBits) | top;
    const uint subnormal = (mantissa | 0x800000u) >> min((24u - mantissaBits) - biasedU, 31u);
    uint magnitude = biased >= -int(mantissaBits) ? subnormal : 0u;
    magnitude = biased >= 1 ? normal : magnitude;
    magnitude = biased >= 31 ? infinity - 1u : magnitude;
    const bool isSpecial = exponent == 0xffu;
    magnitude = isSpecial ? special : magnitude;
    if (!signedFormat) magnitude = (negative && !(isSpecial && mantissa != 0u)) ? 0u : magnitude;
    return sign | magnitude;
}
static inline float aps5_quantize(float texel, uint4 words) {
    const float scale = as_type<float>(words.y);
    const float lower = words.w != 0u ? as_type<float>(0xbf800000u) : 0.0f;
    const float clamped = fast::clamp(isnan(texel) ? 0.0f : texel, lower, 1.0f);
)";
        text += "    const float product = " + FMul("clamped", "scale") + ";\n";
        text += "    const float clampedSpread = " + FMul("clamped", "4097.0f") + ";\n";
        text += "    const float clampedHigh = " + FSub("clampedSpread", FSub("clampedSpread", "clamped")) + ";\n";
        text += "    const float scaleSpread = " + FMul("scale", "4097.0f") + ";\n";
        text += "    const float scaleHigh = " + FSub("scaleSpread", FSub("scaleSpread", "scale")) + ";\n";
        text += "    const float clampedLow = " + FSub("clamped", "clampedHigh") + ";\n";
        text += "    const float scaleLow = " + FSub("scale", "scaleHigh") + ";\n";
        text += "    float error = " + FSub(FMul("clampedHigh", "scaleHigh"), "product") + ";\n";
        text += "    error = " + FAdd("error", FMul("clampedHigh", "scaleLow")) + ";\n";
        text += "    error = " + FAdd("error", FMul("clampedLow", "scaleHigh")) + ";\n";
        text += "    error = " + FAdd("error", FMul("clampedLow", "scaleLow")) + ";\n";
        text += "    const float below = floor(product);\n";
        text += "    const float fraction = " + FSub("product", "below") + ";\n";
        text += R"(    const float above = below + 1.0f;
    const float even = rint(product);
    const float broken = error > 0.0f ? above : (error < 0.0f ? below : even);
    const float level = fraction == 0.5f ? broken : even;
    const float quantized = level * as_type<float>(words.z);
    return words.x != 0u ? quantized : texel;
}

)";
        return text;
    }

    std::string FormatStoreComponent(const BufferFormatInfo& info, std::uint32_t component, const std::string& data) const {
        if (info.format == IrBufferFormat::Format6E4Float) throw std::runtime_error("MSL emitter: stores a 10_10_10_2 float format, which is not implemented");
        const auto bits = info.componentBits[component];
        const std::uint32_t mask = bits >= 32u ? 0xffffffffu : (1u << bits) - 1u;
        switch (info.type) {
        case FormatComponentType::Uint: return bits >= 32u ? data : "min(" + data + ", " + Hex(mask) + ")";
        case FormatComponentType::Sint:
            if (bits >= 32u) return data;
            return "(as_type<uint>(min(max(as_type<int>(" + data + "), as_type<int>(" + Hex(~(mask >> 1u)) + ")), as_type<int>(" + Hex(mask >> 1u) + "))) & " + Hex(mask) + ")";
        case FormatComponentType::Unorm:
        case FormatComponentType::Uscaled: return "aps5_norm_store(" + data + ", " + Hex(mask) + ", false)";
        case FormatComponentType::Snorm:
            if (bits == 2u) return "aps5_two_bit_snorm_store(" + data + ")";
            return "(aps5_norm_store(" + data + ", " + Hex(mask >> 1u) + ", true) & " + Hex(mask) + ")";
        case FormatComponentType::Sscaled: return "(aps5_norm_store(" + data + ", " + Hex(mask >> 1u) + ", true) & " + Hex(mask) + ")";
        case FormatComponentType::Float:
            if (bits == 32u) return data;
            if (bits == 16u) return "aps5_small_float_rtz(" + data + ", 10u, true)";
            if (bits == 11u || bits == 10u) return "aps5_small_float_rtz(" + data + ", " + Hex(bits - 5u) + ", false)";
            throw std::runtime_error("MSL emitter: buffer float format component width is not supported for stores");
        default: throw std::runtime_error("MSL emitter: buffer format component type is not supported");
        }
    }

    static std::uint32_t DmaskIndex(std::uint32_t dmask, std::uint32_t component) {
        std::uint32_t index = 0;
        for (std::uint32_t bit = 0; bit < component; bit++) index += (dmask >> bit) & 1u;
        return index;
    }

    void ImageWrite(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        const auto& images = program.Info().images;
        if (memory.resource >= images.size()) throw std::runtime_error("MSL emitter: an image store names no image");
        const auto& base = images[memory.resource];
        const bool tabled = base.table != NoTable;
        if (memory.dataBits != 32u && memory.dataBits != 16u) throw std::runtime_error("MSL emitter: an image store is neither 16-bit nor 32-bit");
        const IrValue* address = instruction.Argument(1)->Resolve();
        if (address->Opcode() != IrOpcode::MakeImageAddress) throw std::runtime_error("MSL emitter: an image address was not constructed by MakeImageAddress");
        const auto modes = tabled ? program.Info().runtimeImageModes.at(memory.resource) : ResourceMaterializer::RuntimeImageModes(base);
        if (modes.empty() && !tabled) throw MslNotYet("image without runtime modes");
        storesImages = true;
        const bool runtimeKind = program.Metadata().bindings.ImageKindSlot(memory.resource).has_value();
        if (tabled) return TableModes(instruction, base, modes, runtimeKind, [&](const ImageResource& mode) { WriteImageMode(instruction, memory, *address, mode); });
        if (modes.size() == 1u) return WriteImageMode(instruction, memory, *address, modes.front());
        const auto selector = PipelineSpecialization::ImageBase + memory.resource * PipelineSpecialization::ImageWords;
        dispatchSpecs.emplace(selector, 0u);
        Line("switch (" + Spec(selector) + ") {");
        for (std::uint32_t index = 0u; index < modes.size(); ++index) {
            if (runtimeKind && ResourceMaterializer::FlatImageMode(modes, index) != index) continue;
            Line("case " + Hex(index) + ": {");
            ++indent;
            WriteImageMode(instruction, memory, *address, modes[index]);
            Line("break;");
            --indent;
            Line("}");
        }
        Line("default: break;");
        Line("}");
    }

    void ImageAtomic(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        const auto& images = program.Info().images;
        if (memory.resource >= images.size()) throw std::runtime_error("MSL emitter: an image atomic names no image");
        const auto& base = images[memory.resource];
        const bool tabled = base.table != NoTable;
        const IrValue* address = instruction.Argument(1)->Resolve();
        if (address->Opcode() != IrOpcode::MakeImageAddress) throw std::runtime_error("MSL emitter: an image address was not constructed by MakeImageAddress");
        const auto modes = tabled ? program.Info().runtimeImageModes.at(memory.resource) : ResourceMaterializer::RuntimeImageModes(base);
        if (modes.empty() && !tabled) throw MslNotYet("image without runtime modes");
        atomicImages = true;
        const bool runtimeKind = program.Metadata().bindings.ImageKindSlot(memory.resource).has_value();
        Line(Declare(instruction) + " = " + (instruction.Type() == IrType::U64 ? "uint2(0u)" : "0u") + ";");
        if (tabled) return TableModes(instruction, base, modes, runtimeKind, [&](const ImageResource& mode) { AtomicImageMode(instruction, memory, *address, mode); });
        if (modes.size() == 1u) return AtomicImageMode(instruction, memory, *address, modes.front());
        const auto selector = PipelineSpecialization::ImageBase + memory.resource * PipelineSpecialization::ImageWords;
        dispatchSpecs.emplace(selector, 0u);
        Line("switch (" + Spec(selector) + ") {");
        for (std::uint32_t index = 0u; index < modes.size(); ++index) {
            if (runtimeKind && ResourceMaterializer::FlatImageMode(modes, index) != index) continue;
            Line("case " + Hex(index) + ": {");
            ++indent;
            AtomicImageMode(instruction, memory, *address, modes[index]);
            Line("break;");
            --indent;
            Line("}");
        }
        Line("default: break;");
        Line("}");
    }

    void AtomicImageMode(const IrValue& instruction, const MemoryInfo& encodedMemory, const IrValue& address, const ImageResource& image) {
        const auto memory = GuestImageMemory(encodedMemory, image);
        if (image.resourceClass != ImageResourceClass::Storage || !image.atomic || image.numericClass != IrTextureNumericClass::Uint) throw std::runtime_error("MSL emitter: an image atomic on an image without an atomic view");
        const auto& info = RdnaImageDimensionInfoFor(image.dimension);
        const auto& addressed = RdnaImageDimensionInfoFor(memory.imageDimension);
        if (info.multisampled != 0u) throw MslNotYet("multisampled image atomic");
        const auto component = [&](std::uint32_t index) { return ImageAddressComponent(address, memory, index); };
        auto condition = Arg(instruction, instruction.ArgumentCount() - 1u);
        const bool layered = memory.imageDimension == RdnaImageDimension::Dim1DArray || memory.imageDimension == RdnaImageDimension::Dim2DArray;
        if (layered && !GcnGuestShaders() && !image.layerRows && (image.dimension == RdnaImageDimension::Dim2D || image.dimension == RdnaImageDimension::Dim1D)) condition = "(" + condition + " && " + component(addressed.coordinateComponents - 1u) + " == 0u)";
        const auto encoded = std::min(info.coordinateComponents, addressed.coordinateComponents);
        if (memory.imageAddressComponents < encoded) throw std::runtime_error("MSL emitter: an image address has too few coordinate components");
        const auto coordinate = [&](std::uint32_t index) { return index < encoded ? component(index) : std::string("0u"); };
        MslImageAtomicOperands operands;
        switch (image.dimension) {
        case RdnaImageDimension::Dim1D: operands.coordinate = "uint2(" + coordinate(0u) + ", 0u)"; break;
        case RdnaImageDimension::Dim1DArray: operands.coordinate = "uint2(" + coordinate(0u) + ", 0u), " + coordinate(1u); break;
        case RdnaImageDimension::Dim2D: operands.coordinate = "uint2(" + coordinate(0u) + ", " + coordinate(1u) + ")"; break;
        case RdnaImageDimension::Dim2DArray: operands.coordinate = "uint2(" + coordinate(0u) + ", " + coordinate(1u) + "), " + coordinate(2u); break;
        case RdnaImageDimension::Dim3D: operands.coordinate = "uint3(" + coordinate(0u) + ", " + coordinate(1u) + ", " + coordinate(2u) + ")"; break;
        default: throw MslNotYet("image dimension");
        }
        const auto opcode = instruction.Opcode();
        if (image.atomic64 != IsImageAtomic64Opcode(opcode)) throw std::runtime_error("MSL emitter: an image atomic and its image view disagree on 64 bits");
        operands.texture = Texture(image, memory.resource);
        operands.value = Arg(instruction, 2);
        if (image.atomic64) {
            RefuseNativeAtomics64(DeviceFeature::Int64Image);
            atomics64 = true;
            std::vector<std::string> texel;
            for (std::uint32_t index = 0; index < info.coordinateComponents; ++index) texel.push_back(coordinate(index));
            const auto name = Name(instruction);
            const MslAtomic64Operands wide{Qword(instruction, 2u), IsMslCompareSwap64(opcode) ? Qword(instruction, 3u) : std::string(), false};
            Line("if (" + condition + ") {");
            ++indent;
            Locked(name + "_", "device", TexelLock(texel), "atomic_thread_fence(mem_flags::mem_device | mem_flags::mem_texture, memory_order_seq_cst, thread_scope_device);", name + " = " + MslAtomic64Texel(opcode, operands.texture, operands.coordinate, name + "_lock", wide) + ";");
            --indent;
            Line("}");
            return;
        }
        if (opcode == IrOpcode::ImageAtomicCmpSwap32 || opcode == IrOpcode::ImageAtomicFCmpSwap32) operands.comparator = Arg(instruction, 3);
        operands.flushDenormals = memory.flushDenormals;
        if (const auto bits = NarrowImageAtomicBits(image); bits != 0u) {
            if (program.Info().images.at(memory.resource).table != NoTable) throw MslNotYet("8- or 16-bit atomic on an image table entry");
            std::vector<std::string> texel;
            for (std::uint32_t index = 0; index < info.coordinateComponents; ++index) texel.push_back(coordinate(index));
            Line("if (" + condition + ") {");
            Line("    " + Name(instruction) + " = " + MslNarrowImageAtomic(opcode, operands, bits, TexelLock(texel), !singleLaneHost) + ";");
            Line("}");
            return;
        }
        Line("if (" + condition + ") {");
        Line("    atomic_thread_fence(mem_flags::mem_texture, memory_order_seq_cst, thread_scope_device);");
        Line("    " + Name(instruction) + " = " + MslImageAtomic32(opcode, operands) + ";");
        if (!AtomicBarrierDisabled()) Line(std::string("    atomic_thread_fence(") + (target.deviceAtomicWorkgroupMemoryBarriers ? "mem_flags::mem_threadgroup" : "mem_flags::mem_device") + ", memory_order_seq_cst, thread_scope_device);");
        Line("}");
    }

    std::string StoredTexel(const IrValue& instruction, const MemoryInfo& memory, const ImageResource& image, const std::string& name) {
        const bool uintImage = image.numericClass == IrTextureNumericClass::Uint;
        const auto data = Arg(instruction, 2);
        const bool narrowUint = NarrowImageAtomicBits(image) != 0u && !NarrowImageAtomicSigned(image);
        BufferFormatInfo sint{};
        if (narrowUint) sint = GetImageFormatInfo(image.conversionFormat);
        else if (image.conversionFormat != IrBufferFormat::Invalid && SampledTextureNumericClass(image.conversionFormat) == IrTextureNumericClass::Sint) {
            sint = GetImageFormatInfo(image.conversionFormat);
            if (image.numericClass != IrTextureNumericClass::Uint || sint.type != FormatComponentType::Sint || sint.packedBitfield || sint.componentCount == 0u || sint.byteSize == 12u) throw std::runtime_error("MSL emitter: storage image conversion format is not a SINT format written through a UINT view");
        }
        const auto storageFormat = image.conversionFormat != IrBufferFormat::Invalid ? GetImageFormatInfo(image.conversionFormat) : BufferFormatInfo{};
        const bool float16 = uintImage && (image.conversionFormat == IrBufferFormat::Format16Float || image.conversionFormat == IrBufferFormat::Format16_16Float || image.conversionFormat == IrBufferFormat::Format16_16_16_16Float);
        const auto dmask = memory.dmask != 0u ? memory.dmask : 1u;
        std::string values[4];
        for (std::uint32_t target = 0; target < 4u; target++) {
            const auto raw = name + "_raw" + Decimal(target);
            Line("uint " + raw + " = 0u;");
            for (std::uint32_t reverse = 4u; reverse != 0u; --reverse) {
                const auto source = reverse - 1u;
                std::string candidate = "0u";
                if (((dmask >> source) & 1u) != 0u) {
                    const auto packedIndex = DmaskIndex(dmask, source);
                    if (memory.dataBits == 16u) candidate = "((" + data + "[" + Decimal(packedIndex / 2u) + "]" + ((packedIndex & 1u) != 0u ? " >> 16u" : "") + ") & 0xffffu)";
                    else candidate = data + "[" + Decimal(packedIndex) + "]";
                }
                Line(raw + " = " + ImageSwizzle(memory.resource, source) + " == " + Hex(target + 4u) + " ? " + candidate + " : " + raw + ";");
            }
            auto value = raw;
            const bool d16 = memory.dataBits == 16u;
            if (d16 && !uintImage) value = HalfBitsToFloatBits(value);
            if (float16 && target < storageFormat.componentCount && !d16) value = FormatStoreComponent(storageFormat, target, value);
            if (target < sint.componentCount && (d16 || sint.componentBits[target] < 32u)) value = d16 ? D16StoreComponent(sint, target, value) : FormatStoreComponent(sint, target, value);
            values[target] = value;
        }
        const bool rawUintStorage = sint.format != IrBufferFormat::Invalid || float16;
        std::string texel;
        if (uintImage || rawUintStorage) texel = "uint4(" + values[0] + ", " + values[1] + ", " + values[2] + ", " + values[3] + ")";
        else texel = "float4(as_type<float>(" + values[0] + "), as_type<float>(" + values[1] + "), as_type<float>(" + values[2] + "), as_type<float>(" + values[3] + "))";
        Line("const " + std::string(uintImage || rawUintStorage ? "uint4 " : "float4 ") + name + "_texel = " + texel + ";");
        texel = name + "_texel";
        if (!rawUintStorage && image.conversionFormat != IrBufferFormat::Invalid) texel = PackedStoreTexel(image, texel, memory.dataBits == 16u);
        if (!uintImage && image.table == NoTable && image.conversionFormat == IrBufferFormat::Invalid) {
            const auto first = PipelineSpecialization::StoreQuantizeBase + memory.resource * PipelineSpecialization::StoreQuantizeWords;
            for (std::uint32_t word = 0; word < PipelineSpecialization::StoreQuantizeWords; ++word) dispatchSpecs.emplace(first + word, 0u);
            const auto words = "uint4(" + Spec(first) + ", " + Spec(first + 1u) + ", " + Spec(first + 2u) + ", " + Spec(first + 3u) + ")";
            texel = "float4(aps5_quantize(" + texel + ".x, " + words + "), aps5_quantize(" + texel + ".y, " + words + "), aps5_quantize(" + texel + ".z, " + words + "), aps5_quantize(" + texel + ".w, " + words + "))";
        }
        Line("const " + std::string(uintImage ? "uint4 " : "float4 ") + name + "_stored = " + texel + ";");
        return name + "_stored";
    }

    std::string PackedStored(const MemoryInfo& memory, const ImageResource& image, const std::string& data, const std::string& name) {
        const auto info = PackedFormat(image);
        if (info.byteSize == 12u) throw std::runtime_error("MSL emitter: stores packed texels of a format the hardware does not write");
        const bool floating = image.numericClass == IrTextureNumericClass::Float;
        std::string values[4];
        for (std::uint32_t component = 0; component < 4u; ++component) {
            values[component] = floating ? "0.0f" : "0u";
            if (component >= info.componentCount) continue;
            const auto bits = info.componentBits[component];
            const auto offset = info.componentBitOffset[component];
            const bool exact = image.numericClass == IrTextureNumericClass::Uint || (bits == 32u && info.type == FormatComponentType::Float && floating);
            if (!exact || offset % 32u + bits > 32u) throw std::runtime_error("MSL emitter: stores packed texels of a format whose bits are not reproducible through the view");
            const auto word = offset / 32u;
            auto value = ((memory.dmask >> word) & 1u) == 0u ? std::string("0u") : data + "[" + Decimal(DmaskIndex(memory.dmask, word)) + "]";
            if (offset % 32u != 0u) value = "(" + value + " >> " + Decimal(offset % 32u) + "u)";
            if (bits < 32u) value = "(" + value + " & " + Hex((1u << bits) - 1u) + ")";
            values[component] = floating ? "as_type<float>(" + value + ")" : value;
        }
        const std::string type = floating ? "float4" : "uint4";
        Line("const " + type + " " + name + "_stored = " + type + "(" + values[0] + ", " + values[1] + ", " + values[2] + ", " + values[3] + ");");
        return name + "_stored";
    }

    void WriteTexel(const MemoryInfo& memory, const ImageResource& image, const std::string& texel, const std::string& level, const std::array<std::string, 3>& coordinates) {
        const auto write = [&](const std::string& texture) {
            switch (image.dimension) {
            case RdnaImageDimension::Dim1D: return texture + ".write(" + texel + ", uint2(" + coordinates[0] + ", 0u))";
            case RdnaImageDimension::Dim1DArray: return texture + ".write(" + texel + ", uint2(" + coordinates[0] + ", 0u), " + coordinates[1] + ")";
            case RdnaImageDimension::Dim2D: return texture + ".write(" + texel + ", uint2(" + coordinates[0] + ", " + coordinates[1] + "))";
            case RdnaImageDimension::Dim2DArray: return texture + ".write(" + texel + ", uint2(" + coordinates[0] + ", " + coordinates[1] + "), " + coordinates[2] + ")";
            case RdnaImageDimension::Dim2DMsaa: return texture + ".write(" + texel + ", uint2(" + coordinates[0] + ", " + coordinates[1] + "))";
            case RdnaImageDimension::Dim2DMsaaArray: return texture + ".write(" + texel + ", uint2(" + coordinates[0] + ", " + coordinates[1] + "), " + coordinates[2] + ")";
            case RdnaImageDimension::Dim3D: return texture + ".write(" + texel + ", uint3(" + coordinates[0] + ", " + coordinates[1] + ", " + coordinates[2] + "))";
            default: throw MslNotYet("image dimension");
            }
        };
        if (image.mipMode != ImageMipMode::DynamicStorage) {
            Line(write(Texture(image, memory.resource)) + ";");
        } else {
            if (image.mipCount == 0u) throw std::runtime_error("MSL emitter: a dynamic storage image has no mip descriptors");
            const auto count = PipelineSpecialization::MipCountBase + memory.resource;
            dispatchSpecs.emplace(count, image.mipCount);
            Line("switch (" + level + ") {");
            for (std::uint32_t mip = 0; mip < image.mipCount; mip++) {
                Line("case " + Hex(mip) + ": if (" + Hex(mip) + " < " + Spec(count) + ") " + write(Texture(image, memory.resource, mip)) + "; break;");
            }
            Line("default: break;");
            Line("}");
        }
    }

    void WriteImageElements(const IrValue& instruction, const MemoryInfo& memory, const IrValue& address, const ImageResource& image) {
        const auto elements = memory.imageByElements;
        if (image.dimension != RdnaImageDimension::Dim2D || memory.dataDwords != 1u || memory.dmask != 1u || memory.dataBits != 32u) throw std::runtime_error("MSL emitter: a MIMG PCK2/PCK4 store outside the measured 2D, one-dword subset");
        if (image.mipMode == ImageMipMode::DynamicStorage && image.table != NoTable) throw MslNotYet("image table store through dynamic mips");
        const auto texelBits = TexelBits(PackedFormat(image));
        if (texelBits == 0u || texelBits % 8u != 0u || texelBits * elements > 32u) throw std::runtime_error("MSL emitter: a MIMG PCK2/PCK4 store whose elements do not fit one dword");
        const auto groupTexels = 32u / texelBits;
        std::string level = "0u";
        if (memory.imageHasMip) {
            const auto component = RdnaImageDimensionInfoFor(memory.imageDimension).coordinateComponents;
            if (memory.imageAddressComponents <= component) throw std::runtime_error("MSL emitter: an image address has no mip level component");
            level = ImageAddressComponent(address, memory, component);
        }
        const auto name = "s" + Decimal(Number(instruction)) + (halves == 2u ? "_h" + Decimal(half) : std::string());
        const auto x = name + "_x";
        const auto y = name + "_y";
        Line("if (" + Arg(instruction, 3) + ") {");
        ++indent;
        Line("const uint " + x + " = " + ImageAddressComponent(address, memory, 0u) + ";");
        Line("const uint " + y + " = " + ImageAddressComponent(address, memory, 1u) + ";");
        Line("const uint " + name + "_level = " + level + ";");
        LevelExtent(name, Texture(image, memory.resource), "min(" + name + "_level, 31u)");
        Line("if (" + x + " < " + name + "_w && " + name + "_w - " + x + " >= " + Decimal(elements) + "u && " + y + " < " + name + "_h) {");
        ++indent;
        const bool bytes = texelBits == 8u;
        if (bytes) {
            Line("const bool " + name + "_z = " + ImageSwizzleMode(memory.resource) + " == 24u;");
            Line("const uint " + name + "_zb = (" + x + " & 1u) | ((" + y + " & 1u) << 1u);");
        }
        for (std::uint32_t element = 0; element < elements; ++element) {
            const auto one = name + "_e" + Decimal(element);
            const auto offset = Decimal(element) + "u";
            auto enabled = "((" + x + " & " + Decimal(groupTexels - 1u) + "u) + " + offset + ") < " + Decimal(groupTexels) + "u";
            auto column = x + " + " + offset;
            auto row = y;
            if (bytes) {
                Line("const uint " + one + "_b = " + name + "_zb + " + offset + ";");
                Line("const uint " + one + "_zy = (" + y + " & 0xfffffffeu) | (" + one + "_b >> 1u);");
                enabled = "(" + name + "_z ? (" + one + "_b < 4u && " + one + "_zy < " + name + "_h) : (" + enabled + "))";
                column = name + "_z ? ((" + x + " & 0xfffffffeu) | (" + one + "_b & 1u)) : " + column;
                row = name + "_z ? " + one + "_zy : " + y;
            }
            Line("if (" + enabled + ") {");
            ++indent;
            Line("const uint " + one + "_x = " + column + ";");
            Line("const uint " + one + "_y = " + row + ";");
            Line("const uint4 " + one + "_source = uint4((" + Arg(instruction, 2) + ".x >> " + Decimal(element * texelBits) + "u) & " + Hex((1u << texelBits) - 1u) + ", 0u, 0u, 0u);");
            WriteTexel(memory, image, PackedStored(memory, image, one + "_source", one), name + "_level", {one + "_x", one + "_y", "0u"});
            --indent;
            Line("}");
        }
        --indent;
        Line("}");
        --indent;
        Line("}");
    }

    void WriteImageMode(const IrValue& instruction, const MemoryInfo& encodedMemory, const IrValue& address, const ImageResource& image) {
        const auto memory = GuestImageMemory(encodedMemory, image);
        if (memory.imagePacked && memory.imageByElements != 0u) return WriteImageElements(instruction, memory, address, image);
        if (image.resourceClass != ImageResourceClass::Storage) throw std::runtime_error("MSL emitter: an image store to a non-storage image");
        const auto& info = RdnaImageDimensionInfoFor(image.dimension);
        const auto& addressed = RdnaImageDimensionInfoFor(memory.imageDimension);
        const auto component = [&](std::uint32_t index) { return ImageAddressComponent(address, memory, index); };
        const bool dynamicMips = image.mipMode == ImageMipMode::DynamicStorage;
        if (dynamicMips && image.table != NoTable) throw MslNotYet("image table store through dynamic mips");
        auto condition = Arg(instruction, 3);
        if ((memory.imageDimension == RdnaImageDimension::Dim2DArray && image.dimension == RdnaImageDimension::Dim1D) || (memory.imageDimension == RdnaImageDimension::Dim3D && image.dimension == RdnaImageDimension::Dim2D)) condition = "(" + condition + " && " + component(2u) + " == 0u)";
        const bool layered = memory.imageDimension == RdnaImageDimension::Dim1DArray || memory.imageDimension == RdnaImageDimension::Dim2DArray;
        if (layered && !GcnGuestShaders() && !image.layerRows && (image.dimension == RdnaImageDimension::Dim2D || (image.dimension == RdnaImageDimension::Dim1D && memory.imageDimension == RdnaImageDimension::Dim1DArray))) condition = "(" + condition + " && " + component(addressed.coordinateComponents - 1u) + " == 0u)";
        const bool volumeSlice = memory.imageDimension == RdnaImageDimension::Dim2DArray && image.dimension == RdnaImageDimension::Dim3D;
        const bool arraySlice = memory.imageDimension == RdnaImageDimension::Dim3D && image.dimension == RdnaImageDimension::Dim2DArray;
        if (volumeSlice || arraySlice) {
            if (dynamicMips) throw std::runtime_error("MSL emitter: stores a 2D-array address to a 3D image or a 3D address to a 2D-array image with dynamic mips, which is not implemented");
            condition = "(" + condition + " && " + component(2u) + " < " + Texture(image, memory.resource) + (volumeSlice ? ".get_depth()" : ".get_array_size()") + ")";
        }
        const auto encoded = std::min(info.coordinateComponents, addressed.coordinateComponents);
        if (memory.imageAddressComponents < encoded) throw std::runtime_error("MSL emitter: an image address has too few coordinate components");
        const auto coordinate = [&](std::uint32_t index) { return index < encoded ? component(index) : std::string("0u"); };
        std::string sampleColumn;
        if (info.multisampled != 0u) {
            if (memory.imagePacked) throw MslNotYet("packed multisampled image store");
            if (std::ranges::find(target.supportedCapabilities, DeviceFeature::StorageImageMultisample) != target.supportedCapabilities.end()) throw MslNotYet("multisampled image store on a target with multisampled storage images");
            if (image.targetMerge) throw MslNotYet("multisampled image store beside a color target merge");
            if (dynamicMips) throw std::runtime_error("MSL emitter: a multisampled image store through dynamic mips");
            if (addressed.multisampled == 0u || memory.imageAddressComponents <= addressed.coordinateComponents) throw std::runtime_error("MSL emitter: a multisampled image store has no sample index");
            const auto shift = PipelineSpecialization::SampleShiftBase + memory.resource;
            dispatchSpecs.emplace(shift, 0u);
            const auto sample = component(addressed.coordinateComponents);
            condition = "(" + condition + " && " + sample + " < (1u << " + Spec(shift) + "))";
            sampleColumn = "((" + coordinate(0u) + " << " + Spec(shift) + ") | " + sample + ")";
        }
        const auto name = "s" + Decimal(Number(instruction)) + (halves == 2u ? "_h" + Decimal(half) : std::string());
        Line("if (" + condition + ") {");
        ++indent;
        const auto texel = memory.imagePacked ? PackedStored(memory, image, Arg(instruction, 2), name) : StoredTexel(instruction, memory, image, name);
        std::string level = "0u";
        if (dynamicMips && memory.imageHasMip) {
            if (memory.imageAddressComponents <= addressed.coordinateComponents) throw std::runtime_error("MSL emitter: an image address has no mip level component");
            level = component(addressed.coordinateComponents);
        }
        WriteTexel(memory, image, texel, level, {sampleColumn.empty() ? coordinate(0u) : sampleColumn, coordinate(1u), coordinate(2u)});
        --indent;
        Line("}");
    }

    std::string D16StoreComponent(const BufferFormatInfo& info, std::uint32_t component, const std::string& half) const {
        switch (info.type) {
        case FormatComponentType::Uint: return FormatStoreComponent(info, component, half);
        case FormatComponentType::Sint: return FormatStoreComponent(info, component, "as_type<uint>(as_type<int>(" + half + " << 16u) >> 16)");
        case FormatComponentType::Float:
            if (info.componentBits[component] == 16u) return half;
            break;
        default: break;
        }
        return FormatStoreComponent(info, component, "aps5_f16_exact(" + half + ")");
    }

    std::string PackedStoreTexel(const ImageResource& image, const std::string& texel, bool d16) {
        const auto info = GetImageFormatInfo(image.conversionFormat);
        const auto remapped = RemapStorageTextureFormat(image.conversionFormat);
        if (image.numericClass != IrTextureNumericClass::Uint) throw std::runtime_error("MSL emitter: a converted image store goes through a float view");
        if (SampledTextureNumericClass(remapped) != IrTextureNumericClass::Uint || remapped == image.conversionFormat || (info.type != FormatComponentType::Uint && info.type != FormatComponentType::Unorm && info.type != FormatComponentType::Float) || !info.packedBitfield || (info.byteSize != 2u && info.byteSize != 4u) || info.componentCount == 0u || info.componentCount > 4u) throw std::runtime_error("MSL emitter: an image conversion format is not a packed 16-bit or 32-bit unsigned integer, unorm or float format");
        if (info.format == IrBufferFormat::Format6E4Float) throw std::runtime_error("MSL emitter: stores a 10_10_10_2 float image, which is not implemented");
        const bool unorm = info.type == FormatComponentType::Unorm || info.type == FormatComponentType::Float;
        if (unorm) {
            for (std::uint32_t component = 0; component < 4u; component++) {
                const auto selector = (image.shaderSwizzle >> (component * 3u)) & 7u;
                if (selector >= 4u && selector - 4u >= info.componentCount && info.byteSize != 2u) throw std::runtime_error("MSL emitter: a converted image store selects a channel the format does not have");
            }
        }
        std::string packed = "0u";
        for (std::uint32_t component = 0; component < info.componentCount; component++) {
            const auto value = texel + "[" + Decimal(component) + "]";
            std::string clamped;
            if (unorm) {
                clamped = FormatStoreComponent(info, component, d16 ? HalfBitsToFloatBits(value) : value);
            } else {
                const auto maximum = Hex(info.componentBits[component] == 32u ? 0xffffffffu : (1u << info.componentBits[component]) - 1u);
                clamped = "(" + value + " < " + maximum + " ? " + value + " : " + maximum + ")";
            }
            const auto shifted = info.componentBitOffset[component] == 0u ? clamped : "(" + clamped + " << " + Hex(info.componentBitOffset[component]) + ")";
            packed = "(" + packed + " | " + shifted + ")";
        }
        return "uint4(" + packed + ", 0u, 0u, 0u)";
    }

    std::string Sampler(std::uint32_t sampler, const ImageResource& image, bool point) {
        if (program.Info().samplers.at(sampler).table != NoTable) {
            constexpr auto binding = RuntimeAbi::Binding::SamplerTable;
            if (!table.active || table.sampler.empty()) throw std::runtime_error("MSL emitter: a sampler table entry is used outside its table access");
            if (!HasDescriptor(binding)) throw std::runtime_error("MSL emitter: a sampler table array was not allocated");
            const auto number = BindingNumber(binding);
            usesSet = true;
            usedBindings.emplace(number, 0u);
            imageKinds[number] = "sampler";
            return "APS5_TABLE_0_" + Decimal(number) + "(aps5_image_0_" + Decimal(number) + ", " + table.sampler + " + " + Decimal((image.depthCompare ? 2u : 0u) + (point ? 1u : 0u)) + "u)";
        }
        const auto kind = DescriptorBindingKind::Samplers;
        const auto& descriptors = program.Metadata().bindings.descriptors;
        const auto group = std::find_if(descriptors.begin(), descriptors.end(), [&](const auto& descriptor) { return descriptor.kind == kind; });
        if (group == descriptors.end()) throw std::runtime_error("MSL emitter: the sampler descriptor group was not allocated");
        const auto found = std::find(group->resources.begin(), group->resources.end(), sampler);
        if (found == group->resources.end()) throw std::runtime_error("MSL emitter: a sampler is absent from its descriptor group");
        const auto element = static_cast<std::uint32_t>(found - group->resources.begin()) + (point ? 1u : 0u);
        const auto place = ElementPlace(kind, element);
        const auto binding = UseBinding(kind, 0u);
        imageKinds[BindingNumber(kind)] = "sampler";
        return "APS5_IMAGE_0_" + binding + "(" + place + ")";
    }

    static MemoryInfo GuestImageMemory(const MemoryInfo& encoded, const ImageResource& image) {
        auto memory = encoded;
        if (!GcnGuestShaders()) return memory;
        const bool line = image.dimension == RdnaImageDimension::Dim1D || image.dimension == RdnaImageDimension::Dim1DArray;
        memory.imageDimension = encoded.imageDimension != RdnaImageDimension::Dim2DArray ? image.dimension : line ? RdnaImageDimension::Dim1DArray : encoded.imageDimension;
        const auto& from = RdnaImageDimensionInfoFor(encoded.imageDimension);
        const auto& to = RdnaImageDimensionInfoFor(memory.imageDimension);
        const bool gradients = (encoded.imageSampleFlags & RdnaImageSampleFlagDerivative) != 0u;
        const auto removed = from.coordinateComponents + (gradients ? 2u * from.spatialComponents : 0u);
        const auto added = to.coordinateComponents + to.multisampled + (gradients ? 2u * to.spatialComponents : 0u);
        if (encoded.imageAddressComponents < removed) throw std::runtime_error("MSL emitter: a GCN image address has fewer components than its coordinates");
        memory.imageAddressComponents = encoded.imageAddressComponents - removed + added;
        return memory;
    }

    static ImageSampleLayout SampleLayout(const MemoryInfo& memory) {
        ImageSampleLayout layout;
        std::uint32_t cursor = 0;
        const auto& info = RdnaImageDimensionInfoFor(memory.imageDimension);
        const auto has = [&](std::uint32_t flag) { return (memory.imageSampleFlags & flag) != 0u; };
        if (has(RdnaImageSampleFlagOffset)) layout.offset = cursor++;
        if (has(RdnaImageSampleFlagBias)) layout.bias = cursor++;
        if (has(RdnaImageSampleFlagCompare)) layout.dref = cursor++;
        if (has(RdnaImageSampleFlagDerivative)) {
            layout.gradX = cursor;
            cursor += info.spatialComponents;
            layout.gradY = cursor;
            cursor += info.spatialComponents;
        }
        layout.coord = cursor;
        cursor += info.coordinateComponents;
        if (has(RdnaImageSampleFlagLod)) layout.lod = cursor++;
        if (has(RdnaImageSampleFlagLodClamp)) layout.clamp = cursor++;
        return layout;
    }

    std::string ImageAddressF32(const IrValue& address, const MemoryInfo& memory, std::uint32_t component) const {
        if (GetRdnaImageAddressComponentLayout(memory.imageSampleFlags, component).bitWidth == 16u) return "as_type<float>(" + HalfBitsToFloatBits(ImageAddressComponent(address, memory, component)) + ")";
        return "as_type<float>(" + ImageAddressComponent(address, memory, component) + ")";
    }

    std::string SampleCoord(const IrValue& address, const MemoryInfo& memory, std::uint32_t first, std::uint32_t components, std::uint32_t encoded, const ImageResource* cube = nullptr, const std::string& texture = {}) const {
        const auto present = std::min(encoded, components);
        const bool cubeFace = cube != nullptr && memory.imageDimension == RdnaImageDimension::Dim2D;
        if (first == NoImageComponent || (encoded < components && ((cube != nullptr && !cubeFace) || encoded == 0u)) || memory.imageAddressComponents < first + present) throw std::runtime_error("MSL emitter: an image address has too few coordinate components");
        const auto component = [&](std::uint32_t index) { return index < present ? ImageAddressF32(address, memory, first + index) : std::string("0.0f"); };
        if (components == 1u) return component(0u);
        auto x = component(0u);
        auto y = component(1u);
        if (cube != nullptr) {
            x = "(" + x + " - 1.0f)";
            y = "(" + y + " - 1.0f)";
        }
        if (components == 3u) {
            auto z = component(2u);
            if (cube != nullptr && GcnGuestShaders()) {
                const auto guest = "uint(" + z + ")";
                z = "float(" + guest + " - ((" + guest + " >> 3u) << 1u))";
            } else if (cube != nullptr) {
                const auto guest = "int(" + z + ")";
                const auto face = "min(" + guest + " & 7, 5)";
                const auto last = "max(int(" + texture + ".get_array_size()) / 6 - 1, 0)";
                z = "float(min(max(" + guest + " >> 3, 0), " + last + ") * 6 + " + face + ")";
            }
            return "float3(" + x + ", " + y + ", " + z + ")";
        }
        return "float2(" + x + ", " + y + ")";
    }

    static std::string ImageScalar(IrTextureNumericClass numericClass) {
        switch (numericClass) {
        case IrTextureNumericClass::Float: return "float";
        case IrTextureNumericClass::Uint: return "uint";
        case IrTextureNumericClass::Sint: return "int";
        default: throw std::runtime_error("MSL emitter: an image has no numeric class");
        }
    }

    void ImageSample(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        const auto& images = program.Info().images;
        const auto& samplers = program.Info().samplers;
        if (memory.resource >= images.size() || memory.sampler >= samplers.size()) throw std::runtime_error("MSL emitter: an image sample names no image or sampler");
        const auto& base = images[memory.resource];
        const bool tabled = base.table != NoTable;
        const SamplerResource* tableSampler = samplers[memory.sampler].table != NoTable ? &samplers[memory.sampler] : nullptr;
        if (memory.dataBits != 32u && memory.dataBits != 16u) throw std::runtime_error("MSL emitter: an image sample is neither 16-bit nor 32-bit");
        const IrValue* address = instruction.Argument(2)->Resolve();
        if (address->Opcode() != IrOpcode::MakeImageAddress) throw std::runtime_error("MSL emitter: an image address was not constructed by MakeImageAddress");
        const auto modes = tabled ? program.Info().runtimeImageModes.at(memory.resource) : ResourceMaterializer::RuntimeImageModes(base);
        if (modes.empty() && !tabled) throw MslNotYet("image without runtime modes");
        const bool runtimeKind = program.Metadata().bindings.ImageKindSlot(memory.resource).has_value();
        std::vector<std::uint32_t> cubeModes(modes.size(), NoCubeMode);
        for (std::uint32_t index = 0u; runtimeKind && index < modes.size(); ++index) {
            const auto flat = ResourceMaterializer::FlatImageMode(modes, index);
            if (flat != index) cubeModes[flat] = index;
        }
        if (tabled && std::ranges::any_of(cubeModes, [](std::uint32_t mode) { return mode != NoCubeMode; })) throw std::runtime_error("MSL emitter: an image table entry has a runtime cube kind");
        Line(Declare(instruction) + " = uint4(0);");
        if (tabled) return TableModes(instruction, base, modes, runtimeKind, [&](const ImageResource& mode) { SampleImageMode(instruction, memory, *address, mode); }, tableSampler);
        if (tableSampler != nullptr) {
            const auto valid = SamplerEntry(instruction, *tableSampler, Arg(instruction, instruction.ArgumentCount() - 1u));
            Line("if (" + valid + ") {");
            ++indent;
            SampleImageModes(instruction, memory, *address, modes, runtimeKind, cubeModes);
            --indent;
            Line("}");
            table = {};
            return;
        }
        SampleImageModes(instruction, memory, *address, modes, runtimeKind, cubeModes);
    }

    void SampleImageModes(const IrValue& instruction, const MemoryInfo& memory, const IrValue& address, const std::vector<ImageResource>& modes, bool runtimeKind, const std::vector<std::uint32_t>& cubeModes) {
        if (modes.size() == 1u) return SampleImageMode(instruction, memory, address, modes.front());
        const auto selector = PipelineSpecialization::ImageBase + memory.resource * PipelineSpecialization::ImageWords;
        dispatchSpecs.emplace(selector, 0u);
        Line("switch (" + Spec(selector) + ") {");
        for (std::uint32_t index = 0u; index < modes.size(); ++index) {
            if (runtimeKind && ResourceMaterializer::FlatImageMode(modes, index) != index) continue;
            Line("case " + Hex(index) + ": {");
            ++indent;
            if (cubeModes[index] != NoCubeMode) {
                Line("if (" + RuntimeImageKindFlag(memory.resource, RuntimeAbi::ImageKindCube) + ") {");
                ++indent;
                SampleImageMode(instruction, memory, address, modes[cubeModes[index]]);
                --indent;
                Line("} else {");
                ++indent;
                SampleImageMode(instruction, memory, address, modes[index]);
                --indent;
                Line("}");
            } else {
                SampleImageMode(instruction, memory, address, modes[index]);
            }
            Line("break;");
            --indent;
            Line("}");
        }
        Line("default: break;");
        Line("}");
    }

    void UnpackGather(const MemoryInfo& memory, const ImageResource& image, const std::string& sampled) {
        if (image.conversionFormat == IrBufferFormat::Invalid) return;
        const auto info = GetImageFormatInfo(image.conversionFormat);
        if (info.componentCount == 0u || info.componentCount > 4u) throw std::runtime_error("MSL emitter: a converted image format has no components");
        const auto selector = ImageSwizzle(memory.resource, GatherComponent(memory));
        for (std::uint32_t texel = 0; texel < 4u; ++texel) {
            std::string parts[4];
            for (std::uint32_t index = 0; index < 4u; ++index) {
                const auto physical = index % info.componentCount;
                parts[index] = "extract_bits(" + sampled + "[" + Decimal(texel) + "], " + Decimal(info.componentBitOffset[physical]) + "u, " + Decimal(info.componentBits[physical]) + "u)";
            }
            Line(sampled + "[" + Decimal(texel) + "] = aps5_swizzle(" + selector + ", uint4(" + parts[0] + ", " + parts[1] + ", " + parts[2] + ", " + parts[3] + "));");
        }
    }

    static std::uint32_t FetchedGatherComponent(const MemoryInfo& memory, const ImageResource& image) {
        return image.conversionFormat == IrBufferFormat::Invalid ? GatherComponent(memory) : 0u;
    }

    void PlaneGatherLod(const MemoryInfo& memory, const IrValue& address, const ImageResource& image, const std::string& texture, const std::string& name, const std::string& scalar, std::uint32_t lodComponent) {
        const auto constant = [&](std::uint32_t id, std::uint32_t value) {
            dispatchSpecs.emplace(id, value);
            return Spec(id);
        };
        const auto state = constant(PipelineSpecialization::GatherLodBase + memory.sampler, 4u << 24u);
        const auto bias = "as_type<float>(" + constant(PipelineSpecialization::GatherLodBiasBase + memory.sampler, 0u) + ")";
        const auto shape = constant(PipelineSpecialization::GatherImageShapeBase + memory.resource, 0u);
        const auto minimum = "(float(" + constant(PipelineSpecialization::GatherImageMinLodBase + memory.resource, 0u) + ") * 0.00390625f)";
        const auto field = [](const std::string& value, std::uint32_t shift, std::uint32_t bits) { return "extract_bits(" + value + ", " + Decimal(shift) + "u, " + Decimal(bits) + "u)"; };
        const auto p = name + "_l";
        Line("if (" + field(state, 24u, 3u) + " != 4u && " + field(state, 24u, 3u) + " != 6u && " + field(state, 27u, 3u) + " != 4u && " + field(state, 27u, 3u) + " != 6u) {");
        ++indent;
        Line("const uint " + p + "n = " + texture + ".get_num_mip_levels();");
        Line("const float " + p + "last = float(max(" + p + "n == 0u ? " + field(shape, 0u, 4u) + " + 1u : " + p + "n, 1u) - 1u);");
        Line("const float " + p + "biased = " + ImageAddressF32(address, memory, lodComponent) + " + " + bias + ";");
        Line("const float " + p + "low = float(" + field(state, 0u, 12u) + ") * 0.00390625f;");
        Line("const float " + p + "raised = max(min(isnan(" + p + "biased) ? " + p + "low : max(" + p + "biased, " + p + "low), float(" + field(state, 12u, 12u) + ") * 0.00390625f), " + minimum + ");");
        Line("const float " + p + "lod = clamp(" + p + "raised, 0.0f, " + p + "last);");
        Line("const float " + p + "level = " + field(state, 30u, 1u) + " != 0u ? clamp(floor(" + minimum + "), 0.0f, " + p + "last) : clamp(ceil(" + p + "lod + 0.5f) - 1.0f, 0.0f, " + p + "last);");
        Line("const uint " + p + "mip = uint(int(" + p + "level));");
        for (std::uint32_t axis = 0; axis < 2u; ++axis) {
            const auto a = p + "xy"[axis];
            Line("const uint " + a + "q = " + texture + (axis == 0u ? ".get_width(0);" : ".get_height(0);"));
            Line("const int " + a + "e = int(max((" + a + "q == 0u ? " + field(shape, axis == 0u ? 4u : 18u, 14u) + " + 1u : " + a + "q) >> " + p + "mip, 1u));");
            Line("const float " + a + "f = floor(" + name + "_c." + "xy"[axis] + " * float(" + a + "e) - 0.5f);");
            Line("const int " + a + "i = int(isnan(" + a + "f) ? -16777216.0f : clamp(" + a + "f, -16777216.0f, 16777216.0f));");
            Line("const uint " + a + "m = " + field(state, axis == 0u ? 24u : 27u, 3u) + ";");
            for (std::uint32_t index = 0; index < 2u; ++index) {
                const auto t = a + Decimal(index);
                Line("const int " + t + " = " + a + "i + " + Decimal(index) + ";");
                Line("const int " + t + "w = " + t + " % " + a + "e;");
                Line("const int " + t + "p = " + t + " % (" + a + "e * 2);");
                Line("const int " + t + "g = " + t + "p < 0 ? " + t + "p + " + a + "e * 2 : " + t + "p;");
                Line("const int " + t + "c = " + a + "m == 0u ? (" + t + "w < 0 ? " + t + "w + " + a + "e : " + t + "w) : " + a + "m == 1u ? (" + t + "g < " + a + "e ? " + t + "g : " + a + "e * 2 - 1 - " + t + "g) : " + a + "m == 2u ? clamp(" + t + ", 0, " + a + "e - 1) : min(" + t + " < 0 ? -1 - " + t + " : " + t + ", " + a + "e - 1);");
            }
        }
        static constexpr std::uint32_t corners[4][2] = {{0u, 1u}, {1u, 1u}, {1u, 0u}, {0u, 0u}};
        std::string values[4];
        for (std::uint32_t index = 0; index < 4u; ++index) values[index] = texture + ".read(uint2(int2(" + p + "x" + Decimal(corners[index][0]) + "c, " + p + "y" + Decimal(corners[index][1]) + "c)), " + p + "mip)." + "xyzw"[FetchedGatherComponent(memory, image)];
        Line(name + "_s = " + scalar + "4(" + values[0] + ", " + values[1] + ", " + values[2] + ", " + values[3] + ");");
        --indent;
        Line("}");
    }

    void LineGather(const IrValue& instruction, const MemoryInfo& memory, const ImageResource& image, const std::string& texture, const std::string& samplerExpression, const std::string& name, const std::string& offset, const std::string& scalar) {
        const bool arrayed = image.dimension == RdnaImageDimension::Dim1DArray;
        const auto coord = arrayed ? name + "_c.x" : name + "_c";
        Line("const uint " + name + "_w = " + texture + ".get_width(0);");
        Line("const float " + name + "_wf = float(" + name + "_w);");
        Line("float " + name + "_left = floor(((" + coord + " * " + name + "_wf) - 0.5f));");
        if (!offset.empty()) Line(name + "_left = (" + name + "_left + float(" + offset + ".x));");
        const auto layer = arrayed ? ", uint(rint(" + name + "_c.y))" : std::string();
        static constexpr const char* channels = "xyzw";
        const auto channel = channels[FetchedGatherComponent(memory, image)];
        for (std::uint32_t index = 0; index < 2u; ++index) {
            const auto at = "((" + name + "_left + " + (index == 0u ? "0.5f" : "1.5f") + ") / " + name + "_wf)";
            Line("const " + scalar + " " + name + "_g" + Decimal(index) + " = " + texture + ".sample(" + samplerExpression + ", float2(" + at + ", 0.5)" + layer + ", level(0.0f))." + channel + ";");
        }
        Line(name + "_s = " + scalar + "4(" + name + "_g0, " + name + "_g1, " + name + "_g1, " + name + "_g0);");
        UnpackGather(memory, image, name + "_s");
        Line(Name(instruction) + " = " + Sampled(memory, image, name + "_s", true) + ";");
    }

    void GatherVolume(const IrValue& instruction, const MemoryInfo& memory, const ImageResource& image, const std::string& texture, const std::string& name, const std::string& scalar) {
        const auto id = PipelineSpecialization::VolumeGatherBase + memory.resource;
        dispatchSpecs.emplace(id, 0u);
        const auto state = Spec(id);
        const char* axes = "xyz";
        const char* sizes[3] = {"get_width(0)", "get_height(0)", "get_depth(0)"};
        const std::uint32_t shifts[3] = {VolumeGather::ClampXShift, VolumeGather::ClampYShift, VolumeGather::ClampZShift};
        for (std::uint32_t axis = 0; axis < 3u; ++axis) {
            const auto p = name + "_" + axes[axis];
            Line("const uint " + p + "m = (" + state + " >> " + Decimal(shifts[axis]) + "u) & 7u;");
            Line("const uint " + p + "e = max(" + texture + "." + sizes[axis] + ", 1u);");
            Line("const float " + p + "r = " + name + "_c." + axes[axis] + ";");
            Line("const float " + p + "f = isnan(" + p + "r) ? 0.0f : (isinf(" + p + "r) ? (" + p + "r < 0.0f ? -4.0f : 4.0f) : " + p + "r);");
            Line("const float " + p + "w = spvFSub(" + p + "f, floor(" + p + "f));");
            Line("const float " + p + "o = spvFSub(" + p + "f, spvFMul(floor(spvFMul(" + p + "f, 0.5f)), 2.0f));");
            Line("const float " + p + "b = fast::clamp(" + p + "f, -4.0f, 4.0f);");
            Line("const uint " + p + "u = as_type<uint>(" + p + "m == 0u ? " + p + "w : (" + p + "m == 1u ? " + p + "o : " + p + "b));");
            Line("const bool " + p + "n = (" + p + "u >> 31u) != 0u;");
            Line("const uint " + p + "x = (" + p + "u >> 23u) & 0xffu;");
            Line("const uint " + p + "t = (" + p + "u & 0x7fffffu) | (" + p + "x != 0u ? 0x800000u : 0u);");
            Line("const uint " + p + "s = min(142u - (" + p + "x != 0u ? " + p + "x : 1u), 40u);");
            Line("const ulong " + p + "q = ulong(" + p + "t) * ulong(" + p + "e) + ((1ul << ulong(" + p + "s - 1u)) - (" + p + "n ? 1ul : 0ul));");
            Line("const int " + p + "g = as_type<int>(uint(" + p + "q >> ulong(" + p + "s)));");
            Line("const int " + p + "a = ((" + p + "n ? -" + p + "g : " + p + "g)" + (axis < 2u ? " - 128" : "") + ") >> 8;");
        }
        const auto resolve = [&](std::uint32_t axis, std::uint32_t count) {
            const auto p = name + "_" + axes[axis];
            const auto extent = "int(" + p + "e)";
            const auto mode = p + "m";
            Line("const int " + p + "l = " + extent + " - 1;");
            Line("const int " + p + "p = " + extent + " * 2;");
            Line("const bool " + p + "once = (" + mode + " & 1u) != 0u;");
            Line("const bool " + p + "half = (" + mode + " & 6u) == 4u;");
            for (std::uint32_t index = 0; index < count; ++index) {
                const auto i = p + "i" + Decimal(index);
                Line("const int " + i + " = " + p + "a" + (index == 1u ? " + 1" : "") + ";");
                Line("const int " + i + "s = " + p + "once ? (" + i + " < 0 ? -1 - " + i + " : " + i + ") : " + i + ";");
            }
            if (count == 2u) {
                Line("const int " + p + "lo = min(" + p + "i0s, " + p + "i1s);");
                Line("const int " + p + "pin = clamp(" + p + "lo, -1, " + p + "l);");
            }
            for (std::uint32_t index = 0; index < count; ++index) {
                const auto i = p + "i" + Decimal(index);
                const auto effective = count == 2u ? "(" + p + "half ? " + p + "pin + (" + i + "s - " + p + "lo) : " + i + "s)" : i + "s";
                Line("const int " + i + "v = " + effective + ";");
                Line("const int " + i + "h = as_type<int>(as_type<uint>(" + i + " + " + p + "p) % as_type<uint>(" + p + "p));");
                Line("const int " + i + "m = " + i + "h < " + extent + " ? " + i + "h : " + p + "p - 1 - " + i + "h;");
                Line("const int " + i + "c = " + mode + " == 0u ? as_type<int>(as_type<uint>(" + i + " + " + extent + ") % as_type<uint>(" + extent + ")) : (" + mode + " == 1u ? " + i + "m : clamp(" + i + "v, 0, " + p + "l));");
                Line("const bool " + i + "o = " + mode + " >= " + (count == 2u ? "4u" : "6u") + " && (" + i + "v < 0 || " + i + "v > " + p + "l);");
            }
        };
        resolve(0u, 2u);
        resolve(1u, 2u);
        resolve(2u, 1u);
        const auto component = FetchedGatherComponent(memory, image);
        std::string border = image.numericClass == IrTextureNumericClass::Float ? "0.0f" : image.numericClass == IrTextureNumericClass::Sint ? "0" : "0u";
        if (image.numericClass == IrTextureNumericClass::Float) {
            const auto borderState = "((" + state + " >> " + Decimal(VolumeGather::BorderShift) + "u) & 3u)";
            const auto white = "(" + borderState + " == " + Decimal(VolumeGather::BorderOpaqueWhite) + "u)";
            const auto opaque = component == 3u ? "(" + white + " || " + borderState + " == " + Decimal(VolumeGather::BorderOpaqueBlack) + "u)" : white;
            Line("const float " + name + "_border = " + opaque + " ? 1.0f : 0.0f;");
            border = name + "_border";
        }
        static constexpr std::uint32_t footprint[4][2] = {{0u, 1u}, {1u, 1u}, {1u, 0u}, {0u, 0u}};
        std::string values[4];
        for (std::uint32_t index = 0; index < 4u; ++index) {
            const auto column = name + "_xi" + Decimal(footprint[index][0]);
            const auto row = name + "_yi" + Decimal(footprint[index][1]);
            const auto slice = name + "_zi0";
            values[index] = name + "_v" + Decimal(index);
            Line("const " + scalar + " " + values[index] + " = (" + column + "o || " + row + "o || " + slice + "o) ? " + border + " : " + texture + ".read(uint3(int3(" + column + "c, " + row + "c, " + slice + "c)), 0)." + "xyzw"[component] + ";");
        }
        Line(name + "_s = " + scalar + "4(" + values[0] + ", " + values[1] + ", " + values[2] + ", " + values[3] + ");");
        UnpackGather(memory, image, name + "_s");
        Line(Name(instruction) + " = " + Sampled(memory, image, name + "_s", true) + ";");
    }

    static std::uint32_t GatherComponent(const MemoryInfo& memory) {
        switch (memory.dmask != 0u ? memory.dmask : 1u) {
        case 0x1u: return 0u;
        case 0x2u: return 1u;
        case 0x4u: return 2u;
        case 0x8u: return 3u;
        default: throw std::runtime_error("MSL emitter: an image gather dmask selects more than one component");
        }
    }

    void PackedRowGather(const IrValue& instruction, const MemoryInfo& memory, const IrValue& address, const ImageResource& image) {
        const auto layout = SampleLayout(memory);
        const bool plane = image.dimension == RdnaImageDimension::Dim2D;
        if (!plane && image.dimension != RdnaImageDimension::Dim1D) throw std::runtime_error("MSL emitter: a packed horizontal gather of an image dimension whose row and slice rules are not measured");
        if (layout.clamp != NoImageComponent || layout.dref != NoImageComponent) throw std::runtime_error("MSL emitter: a packed horizontal gather with depth comparison or an LOD clamp, which is not implemented");
        if (RdnaImageDimensionInfoFor(memory.imageDimension).coordinateComponents < RdnaImageDimensionInfoFor(image.dimension).coordinateComponents) throw std::runtime_error("MSL emitter: an image address has too few coordinate components");
        const auto texelBits = TexelBits(PackedFormat(image));
        if (texelBits > 32u) return;
        const auto name = Name(instruction) + "_m" + Decimal(sampleModes++);
        const auto texture = Texture(image, memory.resource);
        const auto axis = [&](std::uint32_t component) { return ImageAddressF32(address, memory, component); };
        const auto scaled = [&](const std::string& left, const std::string& right) { return target.fusedExactArithmetic ? "aps5_fma(" + left + ", " + right + ", -0.0f)" : "spvFMul(" + left + ", " + right + ")"; };
        Line("const int " + name + "_w = int(" + texture + ".get_width(0));");
        Line("const int " + name + "_anchor = int(floor(" + scaled(axis(0u), "float(" + name + "_w)") + " - 0.5f));");
        std::string row = "0";
        if (plane) {
            Line("const int " + name + "_h = int(" + texture + ".get_height(0));");
            Line("const int " + name + "_raw = int(floor(" + scaled(axis(1u), "float(" + name + "_h)") + "));");
            row = "min(max(" + name + "_raw, 0), " + name + "_h - 1)";
        }
        std::string words[4] = {"0u", "0u", "0u", "0u"};
        for (std::uint32_t element = 0; element < 4u; ++element) {
            const auto texel = name + "_e" + Decimal(element);
            Line("const " + VectorTypeOf(image.numericClass) + " " + texel + " = " + texture + ".read(uint2(int2(min(max(" + name + "_anchor + " + Decimal(element) + " - 1, 0), " + name + "_w - 1), " + row + ")), 0u);");
            Line("const uint " + texel + "_bits = " + PackedTexel(memory, image, texel) + ".x;");
            const auto word = element * texelBits / 32u;
            const auto shift = element * texelBits % 32u;
            words[word] = "(" + words[word] + " | (" + texel + "_bits << " + Decimal(shift) + "u))";
            if (shift != 0u && shift + texelBits > 32u) words[word + 1u] = "(" + words[word + 1u] + " | (" + texel + "_bits >> " + Decimal(32u - shift) + "u))";
        }
        std::string selected[4] = {"0u", "0u", "0u", "0u"};
        std::uint32_t next = 0;
        for (std::uint32_t bit = 0; bit < 4u; ++bit) {
            if (((memory.dmask >> bit) & 1u) != 0u) selected[next++] = words[bit];
        }
        const auto result = "uint4(" + selected[0] + ", " + selected[1] + ", " + selected[2] + ", " + selected[3] + ")";
        Line(Name(instruction) + " = " + (plane ? name + "_raw < " + name + "_h ? " + result + " : uint4(0u)" : result) + ";");
    }

    void SampleImageMode(const IrValue& instruction, const MemoryInfo& encodedMemory, const IrValue& address, const ImageResource& image) {
        const auto memory = GuestImageMemory(encodedMemory, image);
        const bool gather = instruction.Opcode() == IrOpcode::ImageGatherRaw;
        const auto name = Name(instruction) + "_m" + Decimal(sampleModes++);
        const auto has = [&](std::uint32_t flag) { return (memory.imageSampleFlags & flag) != 0u; };
        if (image.constantSwizzle) {
            const auto scalar = ImageScalar(image.numericClass);
            const auto one = image.numericClass == IrTextureNumericClass::Float ? std::string("1.0f") : image.numericClass == IrTextureNumericClass::Sint ? std::string("1") : std::string("1u");
            const auto zero = image.numericClass == IrTextureNumericClass::Float ? std::string("0.0f") : image.numericClass == IrTextureNumericClass::Sint ? std::string("0") : std::string("0u");
            std::string channels[4];
            for (std::uint32_t channel = 0; channel < 4u; ++channel) channels[channel] = "(" + ImageSwizzle(memory.resource, gather ? GatherComponent(memory) : channel) + " == 1u ? " + one + " : " + zero + ")";
            Line("const " + scalar + "4 " + name + "_s = " + scalar + "4(" + channels[0] + ", " + channels[1] + ", " + channels[2] + ", " + channels[3] + ");");
            Line(Name(instruction) + " = " + Sampled(memory, image, name + "_s", gather) + ";");
            return;
        }
        if (image.srgbDecode) throw MslNotYet("sample of an sRGB image");
        if (memory.imagePacked) return PackedRowGather(instruction, memory, address, image);
        if (image.resourceClass != ImageResourceClass::Sampled) throw std::runtime_error("MSL emitter: samples a non-sampled image");
        const auto layout = SampleLayout(memory);
        const bool dref = layout.dref != NoImageComponent;
        if (!dref && image.depthCompare) throw MslNotYet("plain sample of a comparison image view");
        if (dref && image.numericClass != IrTextureNumericClass::Float) throw std::runtime_error("MSL emitter: a depth compare samples an integer image");
        const bool emulatedCompare = dref && (image.emulatedCompare & EmulatedCompare::Enabled) != 0u;
        if (dref && gather && has(RdnaImageSampleFlagGatherHorizontal)) throw std::runtime_error("MSL emitter: a horizontal comparison gather of a color texture, which is not implemented");
        if (dref && !emulatedCompare && !image.depthCompare) throw MslNotYet("depth-compare sample of an image view without comparison");
        if (dref && image.conversionFormat != IrBufferFormat::Invalid) throw std::runtime_error("MSL emitter: a depth compare reads a packed integer image");
        const auto& info = RdnaImageDimensionInfoFor(image.dimension);
        const auto& addressed = RdnaImageDimensionInfoFor(memory.imageDimension);
        if (info.multisampled != 0u) throw MslNotYet("multisampled sample");
        const auto& sampler = program.Info().samplers.at(memory.sampler);
        const auto scalar = ImageScalar(image.numericClass);
        const auto texture = Texture(image, memory.resource);
        const bool point = image.numericClass == IrTextureNumericClass::Uint || image.numericClass == IrTextureNumericClass::Sint || image.conversionFormat != IrBufferFormat::Invalid || image.depthBits;
        const auto samplerExpression = Sampler(memory.sampler, image, point);
        if (image.cube && image.dimension != RdnaImageDimension::Dim2DArray) throw std::runtime_error("MSL emitter: a cube image is not a 2D array");
        const bool lineCompare = image.depthCompare && !image.cube && info.coordinateComponents >= 2u && (image.remappedDepth1D || memory.imageDimension == RdnaImageDimension::Dim1D || memory.imageDimension == RdnaImageDimension::Dim1DArray);
        if (lineCompare) {
            if (memory.imageAddressComponents <= layout.coord) throw std::runtime_error("MSL emitter: an image address has too few coordinate components");
            const auto x = ImageAddressF32(address, memory, layout.coord);
            const bool layered = memory.imageDimension == RdnaImageDimension::Dim1DArray || (image.remappedDepth1D && image.dimension == RdnaImageDimension::Dim2DArray);
            std::string third;
            if (info.coordinateComponents == 3u) {
                const auto index = layered ? 1u : 2u;
                if (addressed.coordinateComponents <= index || memory.imageAddressComponents <= layout.coord + index) throw std::runtime_error("MSL emitter: an image address has too few coordinate components");
                third = ", " + ImageAddressF32(address, memory, layout.coord + index);
            }
            Line("const " + std::string(info.coordinateComponents == 2u ? "float2 " : "float3 ") + name + "_c = " + (info.coordinateComponents == 2u ? "float2(" : "float3(") + x + ", 0.5f" + third + ");");
        } else {
            Line("const " + std::string(info.coordinateComponents == 1u ? "float " : info.coordinateComponents == 2u ? "float2 " : "float3 ") + name + (image.layerRows ? "_g" : "_c") + " = " + SampleCoord(address, memory, layout.coord, info.coordinateComponents, addressed.coordinateComponents, image.cube ? &image : nullptr, texture) + ";");
        }
        if (image.layerRows) {
            if (dref || gather || (memory.imageSampleFlags != RdnaImageSampleFlagLevelZero && memory.imageSampleFlags != RdnaImageSampleFlagLod)) throw std::runtime_error("MSL emitter: reads a 1D array laid out as rows of a 2D image other than by image_sample_lz or image_sample_l");
            Line("const uint " + name + "_rows = " + texture + ".get_height(0);");
            Line("const float " + name + "_row = rint(" + name + "_g.y);");
            Line("const float2 " + name + "_c = float2(" + name + "_g.x, ((isnan(" + name + "_row) ? 0.0f : clamp(" + name + "_row, 0.0f, float((" + name + "_rows >> 1u) - 1u))) * 2.0f + 1.0f) / float(" + name + "_rows));");
        }
        std::string reference;
        if (dref && !emulatedCompare) {
            if (memory.imageAddressComponents <= layout.dref) throw std::runtime_error("MSL emitter: an image address has no depth reference");
            const auto& bindings = program.Metadata().bindings;
            const auto kindSlot = bindings.ImageKindSlot(memory.resource);
            std::string unorm16;
            if (kindSlot.has_value()) {
                unorm16 = RuntimeImageKindFlag(memory.resource, RuntimeAbi::ImageKindUnorm16Reference);
            } else {
                const auto id = PipelineSpecialization::CompareReferenceFormatBase + memory.resource;
                dispatchSpecs.emplace(id, 0u);
                unorm16 = Spec(id) + " == " + Hex(static_cast<std::uint32_t>(IrBufferFormat::Format16UNorm));
            }
            const auto raw = name + "_r0";
            reference = name + "_r";
            Line("const float " + raw + " = " + ImageAddressF32(address, memory, layout.dref) + ";");
            Line("const float " + reference + " = " + unorm16 + " ? ((" + raw + " >= 0.0f && " + raw + " <= 1.0f) ? clamp(rint(" + raw + " * 65535.0f), 0.0f, 65535.0f) / 65535.0f : " + raw + ") : " + raw + ";");
        }
        const auto coordinates = [&](const std::string& coord) -> std::string {
            switch (image.dimension) {
            case RdnaImageDimension::Dim1D: return "float2(" + coord + ", 0.5)";
            case RdnaImageDimension::Dim1DArray: return "float2(" + coord + ".x, 0.5), uint(rint(" + coord + ".y))";
            case RdnaImageDimension::Dim2D: return coord;
            case RdnaImageDimension::Dim2DArray: return coord + ".xy, uint(rint(" + coord + ".z))";
            case RdnaImageDimension::Dim3D: return coord;
            default: throw MslNotYet("image dimension");
            }
        };
        const bool hasOffset = layout.offset != NoImageComponent && !image.cube;
        const bool foldsOffset = hasOffset && !gather && FoldsTexelOffsets(sampler) && ResourceMaterializer::UnnormalizedSampleMismatch(image) == nullptr;
        std::string offset;
        std::string foldedOffset;
        if (hasOffset) {
            const auto component = GetRdnaImageAddressComponentLayout(memory.imageSampleFlags, layout.offset);
            const auto argument = component.bitOffset / 32u;
            const IrValue* value = component.bitWidth == 32u && argument < address.ArgumentCount() ? address.Argument(argument)->Resolve() : nullptr;
            std::array<std::string, 3> values{};
            if (value != nullptr && value->HasImmediate()) {
                const auto bits = value->ImmediateU32();
                for (std::uint32_t index = 0; index < info.spatialComponents; ++index) {
                    const auto field = (bits >> (index * 8u)) & 0x3fu;
                    values[index] = std::to_string(static_cast<std::int32_t>(field ^ 0x20u) - 0x20);
                }
            } else {
                const bool gatherExtended = std::find(target.supportedCapabilities.begin(), target.supportedCapabilities.end(), DeviceFeature::ImageGatherExtended) != target.supportedCapabilities.end();
                const bool operand = target.nonConstantImageOffsets && gatherExtended;
                if (!operand && !foldsOffset) throw MslNotYet("image sample with a texel offset that is not a constant");
                if (memory.imageAddressComponents <= layout.offset) throw std::runtime_error("MSL emitter: an image address has no texel offset");
                Line("const int " + name + "_o = as_type<int>(" + ImageAddressComponent(address, memory, layout.offset) + ");");
                for (std::uint32_t index = 0; index < info.spatialComponents; ++index) values[index] = "extract_bits(" + name + "_o, " + Decimal(index * 8u) + "u, 6u)";
                if (!operand) values = {};
            }
            if (image.remappedDepth1D && info.spatialComponents >= 2u && !values[0].empty()) values[1] = "0";
            if (!values[0].empty()) offset = info.spatialComponents == 1u ? "int2(" + values[0] + ", 0)" : info.spatialComponents == 2u ? "int2(" + values[0] + ", " + values[1] + ")" : "int3(" + values[0] + ", " + values[1] + ", " + values[2] + ")";
            if (!gather && (foldsOffset || SamplesBaseLevelIfUnnormalized(sampler))) {
                if (info.coordinateComponents != info.spatialComponents) throw MslNotYet("texel offset folded into an arrayed coordinate");
                std::string packed = name + "_po";
                Line("const int " + packed + " = as_type<int>(" + ImageAddressComponent(address, memory, layout.offset) + ");");
                std::string folded[3];
                for (std::uint32_t index = 0; index < info.spatialComponents; ++index) {
                    const auto field = image.remappedDepth1D && index == 1u ? std::string("0.0f") : "float(extract_bits(" + packed + ", " + Decimal(index * 8u) + "u, 6u))";
                    folded[index] = FAdd(info.spatialComponents == 1u ? name + "_c" : name + "_c." + "xyz"[index], field);
                }
                foldedOffset = name + "_fc";
                const auto type = info.spatialComponents == 1u ? std::string("float") : "float" + Decimal(info.spatialComponents);
                Line("const " + type + " " + foldedOffset + " = " + (info.spatialComponents == 1u ? folded[0] : type + "(" + folded[0] + ", " + folded[1] + (info.spatialComponents == 3u ? ", " + folded[2] : std::string()) + ")") + ";");
            }
        }
        if (emulatedCompare) return EmulatedCompareSample(instruction, memory, address, image, texture, name, layout, gather);
        if (IsConvertedUnormTextureFormat(image.conversionFormat) && !gather) return EmulatedSample(instruction, memory, image, texture, name, offset);
        Line(scalar + "4 " + name + "_s;");
        const auto sampled = name + "_s";
        const bool unpacks = image.srgbDecode || image.conversionFormat != IrBufferFormat::Invalid;
        if (gather) {
            const bool converted = image.conversionFormat != IrBufferFormat::Invalid && !image.srgbDecode;
            if (unpacks && !converted) throw MslNotYet("gather of an sRGB image");
            if (converted && image.numericClass != IrTextureNumericClass::Uint) throw std::runtime_error("MSL emitter: a converted image is not uint");
            if (converted) {
                const auto info = GetImageFormatInfo(image.conversionFormat);
                const bool packed = info.packedBitfield && (info.byteSize == 2u || info.byteSize == 4u) && info.componentCount != 0u && info.componentCount <= 4u;
                const bool kind = info.type == FormatComponentType::Uint || info.type == FormatComponentType::Unorm || info.type == FormatComponentType::Float;
                if (!packed || !kind) throw MslNotYet("gather of a converted image that is not a packed 16-bit or 32-bit format");
            }
            if (layout.clamp != NoImageComponent) throw std::runtime_error("MSL emitter: a gather has an LOD clamp");
            if (image.remappedDepth1D) throw std::runtime_error("MSL emitter: an unsupported 1D gather variant");
            if (dref && image.dimension != RdnaImageDimension::Dim2D && image.dimension != RdnaImageDimension::Dim2DArray) throw std::runtime_error("MSL emitter: a comparison gather of an image that is not 2D");
            if (image.dimension == RdnaImageDimension::Dim1D || image.dimension == RdnaImageDimension::Dim1DArray) {
                if (!has(RdnaImageSampleFlagLevelZero) || has(RdnaImageSampleFlagGatherHorizontal)) throw MslNotYet("1D gather variant");
                LineGather(instruction, memory, image, texture, samplerExpression, name, offset, scalar);
                return;
            }
            if (image.dimension == RdnaImageDimension::Dim3D) {
                if (!has(RdnaImageSampleFlagLevelZero) || has(RdnaImageSampleFlagGatherHorizontal) || hasOffset) throw MslNotYet("3D gather variant");
                GatherVolume(instruction, memory, image, texture, name, scalar);
                return;
            }
            if (image.dimension != RdnaImageDimension::Dim2D && image.dimension != RdnaImageDimension::Dim2DArray) throw MslNotYet("gather of this image dimension");
            if (has(RdnaImageSampleFlagGatherHorizontal)) throw MslNotYet("horizontal gather");
            static constexpr const char* components[] = {"component::x", "component::y", "component::z", "component::w"};
            const auto gatherOffset = hasOffset ? offset : std::string("int2(0)");
            if (dref) {
                Line(sampled + " = " + texture + ".gather_compare(" + samplerExpression + ", " + coordinates(name + "_c") + ", " + reference + ", " + gatherOffset + ");");
                Line(Name(instruction) + " = " + Sampled(memory, image, sampled, true) + ";");
                return;
            }
            Line(sampled + " = " + texture + ".gather(" + samplerExpression + ", " + coordinates(name + "_c") + ", " + gatherOffset + ", " + components[converted ? 0u : GatherComponent(memory)] + ");");
            static const char* gatherConstText = std::getenv("APS5_GATHER_CONST");
            if (gatherConstText != nullptr) {
                const auto value = static_cast<std::uint32_t>(std::strtoul(gatherConstText, nullptr, 0));
                const auto component = image.numericClass == IrTextureNumericClass::Sint ? "as_type<int>(" + Hex(value) + ")" : image.numericClass == IrTextureNumericClass::Uint ? Hex(value) : "as_type<float>(" + Hex(std::bit_cast<std::uint32_t>(static_cast<float>(value))) + ")";
                Line(sampled + " = " + scalar + "4(" + component + ");");
            }
            const bool fetchesLevel = has(RdnaImageSampleFlagLod) && layout.lod != NoImageComponent && image.dimension == RdnaImageDimension::Dim2D && !image.cube && layout.offset == NoImageComponent;
            if (fetchesLevel && program.Info().images.at(memory.resource).table == NoTable && sampler.table == NoTable) PlaneGatherLod(memory, address, image, texture, name, scalar, layout.lod);
            UnpackGather(memory, image, sampled);
            Line(Name(instruction) + " = " + Sampled(memory, image, sampled, true) + ";");
            return;
        }
        const bool implicitLod = !ImageSampleExplicitLod(memory.imageSampleFlags, program.Resources().stage);
        const auto spatial = info.spatialComponents;
        std::string gradX;
        std::string gradY;
        std::string lod;
        std::string lodBias;
        if (has(RdnaImageSampleFlagDerivative)) {
            gradX = SampleCoord(address, memory, layout.gradX, spatial, addressed.spatialComponents);
            gradY = SampleCoord(address, memory, layout.gradY, spatial, addressed.spatialComponents);
        } else if (!implicitLod) {
            lod = has(RdnaImageSampleFlagLod) ? ImageAddressF32(address, memory, layout.lod) : std::string("0.0f");
        } else if (layout.bias != NoImageComponent) {
            lodBias = ImageAddressF32(address, memory, layout.bias);
        }
        const auto unclampedLod = lod;
        std::string lodClamp;
        std::string viewClamp;
        const bool descriptorClamp = target.shaderImageMinLod && image.table == NoTable;
        if (layout.clamp != NoImageComponent || descriptorClamp) {
            if (std::find(target.supportedCapabilities.begin(), target.supportedCapabilities.end(), DeviceFeature::MinLod) == target.supportedCapabilities.end()) throw std::runtime_error("MSL emitter: clamps an LOD without the device's shaderResourceMinLod");
            if (layout.clamp != NoImageComponent) lodClamp = ImageAddressF32(address, memory, layout.clamp);
            if (descriptorClamp) {
                const auto id = PipelineSpecialization::MinLodBase + memory.resource;
                dispatchSpecs.emplace(id, 0u);
                viewClamp = "as_type<float>(" + Spec(id) + ")";
            }
        }
        const auto clampLod = [&](std::string value) {
            if (!lodClamp.empty()) value = "fast::max(" + value + ", " + lodClamp + ")";
            if (!viewClamp.empty()) value = "(" + viewClamp + " > 0.0f ? fast::max(" + value + ", " + viewClamp + ") : " + value + ")";
            return value;
        };
        std::string minLod;
        if (!lod.empty()) {
            if (!lodClamp.empty() || !viewClamp.empty()) lod = clampLod(lod);
        } else if (!lodClamp.empty() || !viewClamp.empty()) {
            minLod = lodClamp.empty() ? viewClamp : viewClamp.empty() ? lodClamp : "fast::max(" + lodClamp + ", " + viewClamp + ")";
        }
        const auto gradient = [&](const std::string& x, const std::string& y) {
            if (spatial == 1u) return "gradient2d(float2(" + x + ", 0.0f), float2(" + y + ", 0.0f))";
            return std::string(image.dimension == RdnaImageDimension::Dim3D ? "gradient3d(" : "gradient2d(") + x + ", " + y + ")";
        };
        const auto sample = [&](const std::string& coord, const std::string& level, const std::string& gx, const std::string& gy, bool clamps, bool offsets) {
            std::string call = texture + (dref ? ".sample_compare(" : ".sample(") + samplerExpression + ", " + coordinates(coord) + (dref ? ", " + reference : std::string());
            if (!level.empty()) call += ", level(" + level + ")";
            if (!gx.empty()) call += ", " + gradient(gx, gy);
            if (level.empty() && gx.empty() && !lodBias.empty()) call += ", bias(" + lodBias + ")";
            if (clamps && !minLod.empty()) call += ", min_lod_clamp(" + minLod + ")";
            if (offsets && !offset.empty()) call += ", " + offset;
            Line(sampled + " = " + (dref ? "float4(" + call + "))" : call + ")") + ";");
        };
        const bool mirrors = !dref && !image.cube && (image.dimension == RdnaImageDimension::Dim1D || image.dimension == RdnaImageDimension::Dim2D) && MirrorsIfUnnormalized(sampler);
        const auto mirrored = [&](const std::string& level, const std::string& gx, const std::string& gy, bool clamps, bool offsets, const std::string& coord) {
            if (!mirrors) return sample(coord, level, gx, gy, clamps, offsets);
            const auto id = PipelineSpecialization::MirrorUnnormalizedBase + memory.sampler;
            dispatchSpecs.emplace(id, 0u);
            Line("if (" + Spec(id) + " != 0u) {");
            ++indent;
            std::string folded[2];
            for (std::uint32_t index = 0; index < spatial; ++index) {
                const auto x = spatial == 1u ? coord : coord + (index == 0u ? ".x" : ".y");
                folded[index] = "((" + Spec(id) + " & " + Hex(1u << index) + ") != 0u ? fast::max(" + x + " < 0.0f ? as_type<float>(as_type<uint>(-" + x + ") - 1u) : " + x + ", 0.5f) : " + x + ")";
            }
            const auto mirroredCoord = name + "_mc" + Decimal(mirrorCount++);
            Line("const " + std::string(spatial == 1u ? "float " : "float2 ") + mirroredCoord + " = " + (spatial == 1u ? folded[0] : "float2(" + folded[0] + ", " + folded[1] + ")") + ";");
            sample(mirroredCoord, level, gx, gy, clamps, offsets);
            --indent;
            Line("} else {");
            ++indent;
            sample(coord, level, gx, gy, clamps, offsets);
            --indent;
            Line("}");
        };
        const auto biased = [&](const std::string& coord, bool offsets) {
            if (!AppliesLodBiasInShader(sampler)) return mirrored(lod, gradX, gradY, true, offsets, coord);
            const auto id = PipelineSpecialization::SamplerLodBiasBase + memory.sampler;
            dispatchSpecs.emplace(id, 0u);
            Line("if (" + Spec(id) + " != 0u) {");
            ++indent;
            const auto bias = "as_type<float>(" + Spec(id) + ")";
            if (!lod.empty()) {
                mirrored(clampLod("(" + unclampedLod + " + " + bias + ")"), "", "", true, offsets, coord);
            } else {
                const auto scale = name + "_bias";
                Line("const float " + scale + " = precise::powr(2.0f, " + (lodBias.empty() ? bias : "(" + bias + " + " + lodBias + ")") + ");");
                auto gx = gradX;
                auto gy = gradY;
                if (gx.empty()) {
                    const auto vector = spatial == 1u ? std::string("float") : "float" + Decimal(spatial);
                    const auto spatialCoord = name + "_dc" + Decimal(mirrorCount++);
                    Line("const " + vector + " " + spatialCoord + " = " + SampleCoord(address, memory, layout.coord, spatial, addressed.spatialComponents) + ";");
                    gx = "dfdx(" + spatialCoord + ")";
                    gy = "dfdy(" + spatialCoord + ")";
                }
                const auto saved = lodBias;
                lodBias.clear();
                mirrored("", "(" + gx + " * " + scale + ")", "(" + gy + " * " + scale + ")", true, offsets, coord);
                lodBias = saved;
            }
            --indent;
            Line("} else {");
            ++indent;
            mirrored(lod, gradX, gradY, true, offsets, coord);
            --indent;
            Line("}");
        };
        const bool alreadyBaseLevel = !implicitLod && !hasOffset && gradX.empty() && !has(RdnaImageSampleFlagLod) && layout.clamp == NoImageComponent;
        if (!dref && !alreadyBaseLevel && SamplesBaseLevelIfUnnormalized(sampler)) {
            const auto id = PipelineSpecialization::UnnormalizedBaseLevelBase + memory.sampler;
            dispatchSpecs.emplace(id, 0u);
            Line("if (" + Spec(id) + " != 0u) {");
            ++indent;
            mirrored("0.0f", "", "", false, false, hasOffset ? foldedOffset : name + "_c");
            --indent;
            Line("} else {");
            ++indent;
            biased(name + "_c", true);
            --indent;
            Line("}");
        } else if (!foldsOffset) {
            biased(name + "_c", true);
        } else if (offset.empty()) {
            biased(foldedOffset, false);
        } else {
            const auto id = PipelineSpecialization::FoldOffsetBase + memory.sampler;
            dispatchSpecs.emplace(id, 0u);
            Line("if (" + Spec(id) + " != 0u) {");
            ++indent;
            biased(foldedOffset, false);
            --indent;
            Line("} else {");
            ++indent;
            biased(name + "_c", true);
            --indent;
            Line("}");
        }
        if (dref) {
            Line(Name(instruction) + " = " + (memory.dataBits == 16u ? D16Texel(memory, image, sampled) : "uint4(as_type<uint>(" + sampled + ".x))") + ";");
            return;
        }
        Line(Name(instruction) + " = " + (memory.dataBits == 16u ? D16Texel(memory, image, sampled) : SampleResult(memory, image, unpacks ? UnpackedTexel(memory, image, sampled) : sampled, false)) + ";");
    }

    void EmulatedCompareSample(const IrValue& instruction, const MemoryInfo& memory, const IrValue& address, const ImageResource& image, const std::string& texture, const std::string& name, const ImageSampleLayout& layout, bool gather) {
        const auto has = [&](std::uint32_t flag) { return (memory.imageSampleFlags & flag) != 0u; };
        if (has(RdnaImageSampleFlagDerivative) || has(RdnaImageSampleFlagLod)) throw std::runtime_error("MSL emitter: an emulated compare has gradients or an explicit LOD");
        const bool arrayed = image.dimension == RdnaImageDimension::Dim2DArray;
        if (image.dimension != RdnaImageDimension::Dim2D && !arrayed) throw std::runtime_error("MSL emitter: an emulated compare reads an image that is not 2D");
        if (image.numericClass != IrTextureNumericClass::Float || image.conversionFormat != IrBufferFormat::Invalid) throw std::runtime_error("MSL emitter: an emulated compare reads a texture that is not float");
        if (memory.imageAddressComponents <= layout.dref) throw std::runtime_error("MSL emitter: an image address has no depth reference");
        const auto parameter = [&](std::uint32_t word) {
            const auto id = PipelineSpecialization::CompareBase + memory.resource * PipelineSpecialization::CompareWords + word;
            dispatchSpecs.emplace(id, 0u);
            return Spec(id);
        };
        Line("const int " + name + "_w = int(" + texture + ".get_width(0));");
        Line("const int " + name + "_h = int(" + texture + ".get_height(0));");
        if (arrayed) Line("const uint " + name + "_l = uint(clamp(int(rint(" + name + "_c.z)), 0, int(" + texture + ".get_array_size()) - 1));");
        const auto reference = name + "_ref";
        Line("float " + reference + " = " + ImageAddressF32(address, memory, layout.dref) + ";");
        Line("if (" + parameter(4u) + " == " + Hex(EmulatedCompare::ReferenceUnorm) + ") " + reference + " = clamp(" + reference + ", 0.0f, 1.0f);");
        Line("if (" + parameter(4u) + " == " + Hex(EmulatedCompare::ReferenceSnorm) + ") " + reference + " = clamp(" + reference + ", -1.0f, 1.0f);");
        const auto modeX = parameter(2u);
        const auto modeY = parameter(3u);
        const auto wrap = [&](const std::string& index, const std::string& extent, const std::string& mode) {
            return "(" + mode + " == " + Hex(EmulatedCompare::AddressWrap) + " ? (" + index + " % " + extent + " + (" + index + " % " + extent + " < 0 ? " + extent + " : 0)) : clamp(" + index + ", 0, " + extent + " - 1))";
        };
        const auto border = "(" + parameter(5u) + " == 1u ? 1.0f : 0.0f)";
        std::string swizzle[3];
        for (std::uint32_t channel = 0; channel < 3u; ++channel) swizzle[channel] = ImageSwizzle(memory.resource, channel);
        static constexpr const char* operations[] = {"<", "==", "<=", ">", "!=", ">="};
        std::uint32_t fetches = 0;
        const auto compared = [&](const std::string& x, const std::string& y) {
            const auto texel = name + "_t" + Decimal(fetches);
            const auto red = name + "_red" + Decimal(fetches);
            const auto result = name + "_cmp" + Decimal(fetches++);
            Line("const int " + texel + "x = " + x + ";");
            Line("const int " + texel + "y = " + y + ";");
            Line("const float4 " + texel + " = " + texture + ".read(uint2(uint(" + wrap(texel + "x", name + "_w", modeX) + "), uint(" + wrap(texel + "y", name + "_h", modeY) + "))" + (arrayed ? ", " + name + "_l" : std::string()) + ", 0);");
            Line("float " + red + " = " + texel + ".w;");
            for (std::uint32_t channel = 3u; channel-- > 0u;) Line("if (" + swizzle[channel] + " == 4u) " + red + " = " + texel + "[" + Decimal(channel) + "];");
            Line("if (" + modeX + " == " + Hex(EmulatedCompare::AddressBorder) + " && !(" + texel + "x >= 0 && " + texel + "x < " + name + "_w)) " + red + " = " + border + ";");
            Line("if (" + modeY + " == " + Hex(EmulatedCompare::AddressBorder) + " && !(" + texel + "y >= 0 && " + texel + "y < " + name + "_h)) " + red + " = " + border + ";");
            Line("float " + result + " = " + parameter(0u) + " == 7u ? 1.0f : 0.0f;");
            for (std::uint32_t index = 0; index < 6u; ++index) {
                const auto test = index == 4u ? "(" + reference + " != " + red + " || isunordered(" + reference + ", " + red + "))" : "(" + reference + " " + operations[index] + " " + red + ")";
                Line("if (" + parameter(0u) + " == " + Decimal(index + 1u) + "u) " + result + " = " + test + " ? 1.0f : 0.0f;");
            }
            Line("if (" + parameter(4u) + " == " + Hex(EmulatedCompare::ReferenceZero) + ") " + result + " = 0.0f;");
            return result;
        };
        std::string offsetX = "0";
        std::string offsetY = "0";
        if (layout.offset != NoImageComponent && !image.cube) {
            if (memory.imageAddressComponents <= layout.offset) throw std::runtime_error("MSL emitter: an image address has no texel offset");
            Line("const int " + name + "_eo = as_type<int>(" + ImageAddressComponent(address, memory, layout.offset) + ");");
            offsetX = "extract_bits(" + name + "_eo, 0u, 6u)";
            offsetY = "extract_bits(" + name + "_eo, 8u, 6u)";
        }
        Line("const float " + name + "_u = " + name + "_c.x * float(" + name + "_w);");
        Line("const float " + name + "_v = " + name + "_c.y * float(" + name + "_h);");
        if (gather) {
            const auto x0 = name + "_gx";
            const auto y0 = name + "_gy";
            Line("const int " + x0 + " = int(floor(" + name + "_u - 0.5f)) + " + offsetX + ";");
            Line("const int " + y0 + " = int(floor(" + name + "_v - 0.5f)) + " + offsetY + ";");
            const auto x1 = "(" + x0 + " + 1)";
            const auto y1 = "(" + y0 + " + 1)";
            const auto first = compared(x0, y1);
            const auto second = compared(x1, y1);
            const auto third = compared(x1, y0);
            const auto fourth = compared(x0, y0);
            Line("const float4 " + name + "_e = float4(" + first + ", " + second + ", " + third + ", " + fourth + ");");
            Line(Name(instruction) + " = " + Sampled(memory, image, name + "_e", true) + ";");
            return;
        }
        Line("float " + name + "_f;");
        Line("if (" + parameter(1u) + " == 0u) {");
        ++indent;
        Line(name + "_f = " + compared("(int(floor(" + name + "_u)) + " + offsetX + ")", "(int(floor(" + name + "_v)) + " + offsetY + ")") + ";");
        --indent;
        Line("} else {");
        ++indent;
        Line("const float " + name + "_cu = " + name + "_u - 0.5f;");
        Line("const float " + name + "_cv = " + name + "_v - 0.5f;");
        Line("const float " + name + "_fu = floor(" + name + "_cu);");
        Line("const float " + name + "_fv = floor(" + name + "_cv);");
        Line("const float " + name + "_wu = " + name + "_cu - " + name + "_fu;");
        Line("const float " + name + "_wv = " + name + "_cv - " + name + "_fv;");
        Line("const int " + name + "_x0 = int(" + name + "_fu) + " + offsetX + ";");
        Line("const int " + name + "_y0 = int(" + name + "_fv) + " + offsetY + ";");
        const auto x0 = name + "_x0";
        const auto y0 = name + "_y0";
        const auto x1 = "(" + x0 + " + 1)";
        const auto y1 = "(" + y0 + " + 1)";
        const auto topLeft = compared(x0, y0);
        const auto topRight = compared(x1, y0);
        Line("const float " + name + "_top = mix(" + topLeft + ", " + topRight + ", " + name + "_wu);");
        const auto bottomLeft = compared(x0, y1);
        const auto bottomRight = compared(x1, y1);
        Line("const float " + name + "_bottom = mix(" + bottomLeft + ", " + bottomRight + ", " + name + "_wu);");
        Line(name + "_f = mix(" + name + "_top, " + name + "_bottom, " + name + "_wv);");
        --indent;
        Line("}");
        std::string channels[4];
        for (std::uint32_t channel = 0; channel < 4u; ++channel) {
            const auto selector = ImageSwizzle(memory.resource, channel);
            channels[channel] = "(" + selector + " == 0u ? 0.0f : (" + selector + " == 1u ? 1.0f : " + name + "_f))";
        }
        Line("const float4 " + name + "_e = float4(" + channels[0] + ", " + channels[1] + ", " + channels[2] + ", " + channels[3] + ");");
        Line(Name(instruction) + " = " + Sampled(memory, image, name + "_e", false) + ";");
    }

    void EmulatedSample(const IrValue& instruction, const MemoryInfo& memory, const ImageResource& image, const std::string& texture, const std::string& name, const std::string& offset) {
        const bool arrayed = image.dimension == RdnaImageDimension::Dim2DArray;
        if (image.dimension != RdnaImageDimension::Dim2D && !arrayed) throw MslNotYet("sample of a converted image that is not 2D");
        const auto parameter = [&](std::uint32_t word) {
            const auto id = PipelineSpecialization::CompareBase + memory.resource * PipelineSpecialization::CompareWords + word;
            dispatchSpecs.emplace(id, 0u);
            return Spec(id);
        };
        Line("const int " + name + "_w = int(" + texture + ".get_width(0));");
        Line("const int " + name + "_h = int(" + texture + ".get_height(0));");
        if (arrayed) Line("const uint " + name + "_l = uint(clamp(int(rint(" + name + "_c.z)), 0, int(" + texture + ".get_array_size()) - 1));");
        const auto address = [&](const std::string& index, const std::string& extent, const std::string& mode) {
            return "(" + mode + " == " + Hex(EmulatedCompare::AddressWrap) + " ? (" + index + " % " + extent + " + (" + index + " % " + extent + " < 0 ? " + extent + " : 0)) : clamp(" + index + ", 0, " + extent + " - 1))";
        };
        const auto modeX = parameter(2u);
        const auto modeY = parameter(3u);
        const auto texel = [&](const std::string& x, const std::string& y) {
            const auto coord = "uint2(uint(" + address(x, name + "_w", modeX) + "), uint(" + address(y, name + "_h", modeY) + "))";
            return texture + ".read(" + coord + (arrayed ? ", " + name + "_l" : std::string()) + ", 0)";
        };
        std::string offsetX = "0";
        std::string offsetY = "0";
        if (!offset.empty()) {
            offsetX = offset + ".x";
            offsetY = offset + ".y";
        }
        Line("const float " + name + "_u = " + name + "_c.x * float(" + name + "_w);");
        Line("const float " + name + "_v = " + name + "_c.y * float(" + name + "_h);");
        Line("float4 " + name + "_f;");
        const auto fetched = [&](const std::string& suffix, const std::string& x, const std::string& y) {
            Line("const uint4 " + name + suffix + " = " + texel(x, y) + ";");
            return "as_type<float4>(" + UnpackedTexel(memory, image, name + suffix) + ")";
        };
        Line("if (" + parameter(1u) + " == 0u) {");
        ++indent;
        Line(name + "_f = " + fetched("_p", "(int(floor(" + name + "_u)) + " + offsetX + ")", "(int(floor(" + name + "_v)) + " + offsetY + ")") + ";");
        --indent;
        Line("} else {");
        ++indent;
        Line("const float " + name + "_cu = " + name + "_u - 0.5f;");
        Line("const float " + name + "_cv = " + name + "_v - 0.5f;");
        Line("const float " + name + "_fu = floor(" + name + "_cu);");
        Line("const float " + name + "_fv = floor(" + name + "_cv);");
        Line("const float " + name + "_wu = rint((" + name + "_cu - " + name + "_fu) * 256.0f) * 0.00390625f;");
        Line("const float " + name + "_wv = rint((" + name + "_cv - " + name + "_fv) * 256.0f) * 0.00390625f;");
        Line("const int " + name + "_x0 = int(" + name + "_fu) + " + offsetX + ";");
        Line("const int " + name + "_y0 = int(" + name + "_fv) + " + offsetY + ";");
        const auto x0 = name + "_x0";
        const auto y0 = name + "_y0";
        const auto x1 = "(" + x0 + " + 1)";
        const auto y1 = "(" + y0 + " + 1)";
        const auto topLeft = fetched("_tl", x0, y0);
        const auto topRight = fetched("_tr", x1, y0);
        Line("const float4 " + name + "_top = mix(" + topLeft + ", " + topRight + ", float4(" + name + "_wu));");
        const auto bottomLeft = fetched("_bl", x0, y1);
        const auto bottomRight = fetched("_br", x1, y1);
        Line("const float4 " + name + "_bottom = mix(" + bottomLeft + ", " + bottomRight + ", float4(" + name + "_wu));");
        Line(name + "_f = mix(" + name + "_top, " + name + "_bottom, float4(" + name + "_wv));");
        --indent;
        Line("}");
        auto floatImage = image;
        floatImage.numericClass = IrTextureNumericClass::Float;
        floatImage.conversionFormat = IrBufferFormat::Invalid;
        Line(Name(instruction) + " = " + Sampled(memory, floatImage, name + "_f", false) + ";");
    }

    std::string Sampled(const MemoryInfo& memory, const ImageResource& image, const std::string& value, bool gather) {
        if (memory.dataBits != 16u) return SampleResult(memory, image, value, gather);
        auto unpacked = image;
        unpacked.srgbDecode = false;
        unpacked.conversionFormat = IrBufferFormat::Invalid;
        return D16Texel(memory, unpacked, value, gather);
    }

    std::string SampleResult(const MemoryInfo& memory, const ImageResource& image, const std::string& value, bool gather) {
        std::string constants;
        if (!gather && program.Info().images.at(memory.resource).table == NoTable) {
            const auto id = PipelineSpecialization::ImageComponentBase + memory.resource;
            dispatchSpecs.emplace(id, 0u);
            constants = Spec(id);
        }
        std::string components[4];
        for (std::uint32_t index = 0; index < 4u; ++index) {
            const auto scalar = value + "[" + Decimal(index) + "]";
            auto component = image.depthUnorm16 ? "uint(" + scalar + " * 65535.0f + 0.5f)" : image.numericClass == IrTextureNumericClass::Uint ? scalar : "as_type<uint>(" + scalar + ")";
            if (image.depthBits && !gather) {
                const auto selector = ImageSwizzle(memory.resource, index);
                component = "(" + selector + " == 4u ? " + component + " : ((" + selector + " == 1u || " + selector + " == 7u) ? 1u : 0u))";
            }
            components[index] = component;
        }
        const auto texel = "uint4(" + components[0] + ", " + components[1] + ", " + components[2] + ", " + components[3] + ")";
        if (constants.empty()) return texel;
        using Component = PipelineSpecialization::ImageComponentConstant;
        static_assert(PipelineSpecialization::ImageComponentBits == 2u && static_cast<std::uint32_t>(Component::None) == 0u && static_cast<std::uint32_t>(Component::IntegerOne) == 2u && static_cast<std::uint32_t>(Component::FloatOne) == 3u);
        return "aps5_component_constants(" + constants + ", " + texel + ")";
    }

    std::string LdsAddress(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        if (memory.kind != ResourceKind::Lds) throw MslNotYet("GDS access");
        if (vertexStage) throw MslNotYet("LDS in a vertex function");
        if (pixelStage) {
            if (!requirements.functionLds || requirements.functionLdsDwords == 0u) throw std::runtime_error("MSL emitter: LDS in a pixel function without its size");
            if (requirements.ldsLock) throw std::runtime_error("MSL emitter: LDS in a pixel function takes the workgroup lock");
            ldsDwords = requirements.functionLdsDwords;
            privateLds = true;
            if (const auto found = requirements.functionLdsAddresses.find(&instruction); found != requirements.functionLdsAddresses.end()) return Hex(found->second + memory.offset);
            return memory.offset == 0u ? Arg(instruction, 0) : "(" + Arg(instruction, 0) + " + " + Hex(memory.offset) + ")";
        }
        const auto* compute = WorkgroupInfo();
        if (compute == nullptr || compute->ldsSizeDwords == 0u) throw std::runtime_error("MSL emitter: LDS access without an LDS size");
        SetLdsSize(compute->ldsSizeDwords);
        return memory.offset == 0u ? Arg(instruction, 0) : "(" + Arg(instruction, 0) + " + " + Hex(memory.offset) + ")";
    }

    struct SharedWords {
        std::string address;
        std::string words;
        std::string limit;
    };

    SharedWords SharedWordAccess(const IrValue& instruction, const std::string& name, std::uint32_t bits) {
        const auto& memory = Memory(instruction);
        if (memory.kind != ResourceKind::Gds || bits != 32u) {
            const auto address = LdsAddress(instruction);
            return {address, "aps5_lds", Hex(ldsDwords)};
        }
        const auto binding = UseBinding(RuntimeAbi::Binding::Gds, 0u);
        Line("APS5_COHERENT device uint* const " + name + "_g = APS5_BUFFER_0_" + binding + "(0);");
        Line("const uint " + name + "_n = uint(APS5_BUFFER_BYTES_0_" + binding + "(0) >> 2u);");
        return {memory.offset == 0u ? Arg(instruction, 0) : "(" + Arg(instruction, 0) + " + " + Hex(memory.offset) + ")", name + "_g", name + "_n"};
    }

    void SharedLoad(const IrValue& instruction, std::uint32_t bits, std::uint32_t components) {
        const auto active = Arg(instruction, instruction.ArgumentCount() - 1u);
        const auto name = Name(instruction);
        const auto [address, words, limit] = SharedWordAccess(instruction, name, bits);
        Line("const uint " + name + "_a = " + address + ";");
        std::string values[4];
        for (std::uint32_t component = 0; component < components; ++component) {
            const auto index = name + "_i" + Decimal(component);
            const auto value = name + "_v" + Decimal(component);
            Line("const uint " + index + " = " + (component == 0u ? name + "_a" : "(" + name + "_a + " + Hex(component * 4u) + ")") + " >> 2u;");
            Line("uint " + value + " = 0u;");
            Line("if (" + active + " && " + index + " < " + limit + ") " + value + " = " + words + "[" + index + "];");
            values[component] = value;
        }
        if (bits != 32u) {
            const auto mask = Hex(bits == 8u ? 0xffu : 0xffffu);
            return Define(instruction, "((" + values[0] + " >> ((" + name + "_a & 3u) << 3u)) & " + mask + ")");
        }
        if (components == 1u) return Define(instruction, values[0]);
        std::string joined;
        for (std::uint32_t component = 0; component < components; ++component) joined += (component == 0u ? "" : ", ") + values[component];
        Define(instruction, "uint" + Decimal(components) + "(" + joined + ")");
    }

    struct LdsReduction {
        const char* atomic;
        bool isSigned;
        std::uint32_t identity;
        int kind;
    };

    static std::optional<LdsReduction> SharedReduction(IrOpcode opcode) {
        switch (opcode) {
        case IrOpcode::SharedAtomicIAdd32: return LdsReduction{"atomic_fetch_add_explicit", false, 0u, 0};
        case IrOpcode::SharedAtomicISub32: return LdsReduction{"atomic_fetch_sub_explicit", false, 0u, 0};
        case IrOpcode::SharedAtomicSMin32: return LdsReduction{"atomic_fetch_min_explicit", true, 0x7fffffffu, 1};
        case IrOpcode::SharedAtomicUMin32: return LdsReduction{"atomic_fetch_min_explicit", false, 0xffffffffu, 1};
        case IrOpcode::SharedAtomicSMax32: return LdsReduction{"atomic_fetch_max_explicit", true, 0x80000000u, 2};
        case IrOpcode::SharedAtomicUMax32: return LdsReduction{"atomic_fetch_max_explicit", false, 0u, 2};
        case IrOpcode::SharedAtomicAnd32: return LdsReduction{"atomic_fetch_and_explicit", false, 0xffffffffu, 3};
        case IrOpcode::SharedAtomicOr32: return LdsReduction{"atomic_fetch_or_explicit", false, 0u, 4};
        case IrOpcode::SharedAtomicXor32: return LdsReduction{"atomic_fetch_xor_explicit", false, 0u, 5};
        default: return std::nullopt;
        }
    }

    static std::string Combine(const LdsReduction& reduction, const std::string& left, const std::string& right) {
        const auto pick = [&](const char* op) {
            const auto condition = reduction.isSigned ? "as_type<int>(" + left + ") " + op + " as_type<int>(" + right + ")" : left + " " + op + " " + right;
            return "((" + condition + ") ? " + left + " : " + right + ")";
        };
        switch (reduction.kind) {
        case 0: return "(" + left + " + " + right + ")";
        case 1: return pick("<");
        case 2: return pick(">");
        case 3: return "(" + left + " & " + right + ")";
        case 4: return "(" + left + " | " + right + ")";
        default: return "(" + left + " ^ " + right + ")";
        }
    }

    std::string SharedAtomicCall(const LdsReduction& reduction, const std::string& index, const std::string& value) const {
        if (reduction.isSigned) return "as_type<uint>(" + std::string(reduction.atomic) + "(" + LdsAtomic("atomic_int") + "(&aps5_lds[" + index + "]), as_type<int>(" + value + "), memory_order_relaxed))";
        return std::string(reduction.atomic) + "(" + LdsAtomic() + "(&aps5_lds[" + index + "]), " + value + ", memory_order_relaxed)";
    }

    std::string LdsFence() const {
        if (deviceLds) return "atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);";
        return target.deviceScopeLdsMemoryBarriers ? "atomic_thread_fence(mem_flags::mem_threadgroup, memory_order_seq_cst, thread_scope_device);" : "atomic_thread_fence(mem_flags::mem_threadgroup, memory_order_seq_cst, thread_scope_threadgroup);";
    }

    bool LaneOrderedShared(const IrValue& instruction) const {
        const auto opcode = instruction.Opcode();
        const bool serialized = SharedUpdate(opcode) && waveLdsBarrier != nullptr;
        return (SharedReduction(opcode).has_value() || serialized) && target.laneOrderedLdsAtomics && !requirements.ldsLock && instruction.HasUses() && !singleLaneHost;
    }

    const char* WaveLdsBarrier(std::uint32_t hostHalves) const {
        const auto* compute = WorkgroupInfo();
        if (program.Resources().stage != IrShaderStage::Compute || compute == nullptr) return nullptr;
        bool writes = false;
        for (const auto* block : program.BlockOrder()) {
            for (const auto* instruction : block->Instructions()) {
                const auto access = SharedAccessOf(instruction->Opcode());
                writes |= access != SharedAccess::None && access != SharedAccess::Read;
            }
        }
        if (!writes) return nullptr;
        const auto threads = std::max(compute->threadsNum[0], 1u) * std::max(compute->threadsNum[1], 1u) * std::max(compute->threadsNum[2], 1u);
        static const bool preferSubgroup = std::getenv("APS5_WAVE_LDS_SUBGROUP") != nullptr;
        if (!preferSubgroup && threads <= program.WaveSize()) return "threadgroup_barrier(mem_flags::mem_threadgroup);";
        if (hostHalves == 2u || (program.WaveSize() == compute->hostSubgroupSize && compute->hostSubgroupSize <= 32u)) return "simdgroup_barrier(mem_flags::mem_threadgroup);";
        return threads <= program.WaveSize() ? "threadgroup_barrier(mem_flags::mem_threadgroup);" : nullptr;
    }

    static bool SharedUpdate(IrOpcode opcode) {
        switch (opcode) {
        case IrOpcode::SharedAtomicFMin32:
        case IrOpcode::SharedAtomicSwap32:
        case IrOpcode::SharedAtomicInc32:
        case IrOpcode::SharedAtomicDec32:
        case IrOpcode::SharedAtomicRsub32:
        case IrOpcode::SharedAtomicFAdd32:
        case IrOpcode::SharedAtomicCmpst32:
        case IrOpcode::SharedAtomicCmpstF32:
        case IrOpcode::SharedAtomicMskor32:
        case IrOpcode::SharedAtomicWrap32:
        case IrOpcode::SharedAtomicFMax32: return true;
        default: return false;
        }
    }

    std::string SharedNext(const IrValue& instruction, const std::string& old, std::uint32_t which) const {
        const auto arg = [&](std::size_t index) { return halves == 2u ? HalfArg(instruction, index, which) : Arg(instruction, index); };
        const auto& memory = Memory(instruction);
        const std::string flush = memory.flushDenormals ? "true" : "false";
        switch (instruction.Opcode()) {
        case IrOpcode::SharedAtomicInc32: return "(" + old + " >= " + arg(1) + " ? 0u : " + old + " + 1u)";
        case IrOpcode::SharedAtomicDec32: return "((" + old + " == 0u || " + old + " > " + arg(1) + ") ? " + arg(1) + " : " + old + " - 1u)";
        case IrOpcode::SharedAtomicRsub32: return "(" + arg(1) + " - " + old + ")";
        case IrOpcode::SharedAtomicCmpst32: return "(" + old + " == " + arg(1) + " ? " + arg(2) + " : " + old + ")";
        case IrOpcode::SharedAtomicCmpstF32: return "(aps5_float_equal(aps5_float_flush(" + old + ", " + flush + "), aps5_float_flush(" + arg(1) + ", " + flush + ")) ? " + arg(2) + " : " + old + ")";
        case IrOpcode::SharedAtomicMskor32: return "((" + old + " & ~" + arg(1) + ") | " + arg(2) + ")";
        case IrOpcode::SharedAtomicWrap32: return "(" + old + " >= " + arg(1) + " ? " + old + " - " + arg(1) + " : " + old + " + " + arg(2) + ")";
        case IrOpcode::SharedAtomicFAdd32: {
            const auto data = arg(1);
            const auto sum = "as_type<uint>(" + FAdd("as_type<float>(aps5_float_flush(" + old + ", " + flush + "))", "as_type<float>(aps5_float_flush(" + data + ", " + flush + "))") + ")";
            return "aps5_fadd_result(" + old + ", " + data + ", aps5_float_flush(" + sum + ", " + (memory.flushDenormalResults ? "true" : "false") + "))";
        }
        default: throw MslNotYet("opcode " + std::string(IrOpcodeName(instruction.Opcode())));
        }
    }

    void SharedUpdateCall(const IrValue& instruction, const std::string& index, std::uint32_t which, const std::string& result) {
        const auto value = halves == 2u ? HalfArg(instruction, 1, which) : Arg(instruction, 1);
        const auto assign = result.empty() ? std::string() : result + " = ";
        if (instruction.Opcode() == IrOpcode::SharedAtomicFMin32 || instruction.Opcode() == IrOpcode::SharedAtomicFMax32) {
            LdsAtomicStatement(index, assign + (deviceLds ? "aps5_device_fminmax" : "aps5_lds_fminmax") + "(&aps5_lds[" + index + "], " + value + ", " + (instruction.Opcode() == IrOpcode::SharedAtomicFMax32 ? "true" : "false") + ", " + (Memory(instruction).flushDenormals ? "true" : "false") + ");");
            return;
        }
        if (instruction.Opcode() == IrOpcode::SharedAtomicSwap32) {
            LdsAtomicStatement(index, assign + "atomic_exchange_explicit(" + LdsAtomic() + "(&aps5_lds[" + index + "]), " + value + ", memory_order_relaxed);");
            return;
        }
        const auto t = index + "t";
        const auto o = index + "o";
        const auto e = index + "e";
        Line(LdsSpace() + " atomic_uint* const " + t + " = " + LdsAtomic() + "(&aps5_lds[" + index + "]);");
        if (requirements.ldsLock) {
            Line("uint " + o + " = 0u;");
            LockedLds(index, "{ " + o + " = atomic_load_explicit(" + t + ", memory_order_relaxed); atomic_store_explicit(" + t + ", " + SharedNext(instruction, o, which) + ", memory_order_relaxed); }");
        } else {
            Line("uint " + o + " = atomic_load_explicit(" + t + ", memory_order_relaxed);");
            Line("while (true) {");
            Line("    uint " + e + " = " + o + ";");
            Line("    if (atomic_compare_exchange_weak_explicit(" + t + ", &" + e + ", " + SharedNext(instruction, o, which) + ", memory_order_relaxed, memory_order_relaxed)) break;");
            Line("    " + o + " = " + e + ";");
            Line("}");
            Line(LdsFence());
        }
        if (!result.empty()) Line(result + " = " + o + ";");
    }

    template <typename Next>
    void PrivateSharedUpdate(const IrValue& instruction, const std::string& address, Next next) {
        const auto name = Name(instruction);
        if (instruction.HasUses()) Line(Declare(instruction) + " = 0u;");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        Line("const uint " + name + "_i = " + address + " >> 2u;");
        Line("if (" + name + "_i < " + Hex(ldsDwords) + ") {");
        ++indent;
        Line("const uint " + name + "_o = aps5_lds[" + name + "_i];");
        Line("aps5_lds[" + name + "_i] = " + next(name + "_o") + ";");
        if (instruction.HasUses()) Line(name + " = " + name + "_o;");
        --indent;
        Line("}");
        --indent;
        Line("}");
    }

    void SharedFloatAtomic(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        if (memory.kind == ResourceKind::Gds && instruction.Opcode() == IrOpcode::SharedAtomicSwap32) return GdsAtomic(instruction, "atomic_exchange_explicit", false);
        if (memory.kind != ResourceKind::Lds) throw MslNotYet("GDS atomic that retries");
        const auto privateAddress = LdsAddress(instruction);
        if (privateLds) return PrivateSharedUpdate(instruction, privateAddress, [&](const std::string& old) {
            if (instruction.Opcode() == IrOpcode::SharedAtomicSwap32) return Arg(instruction, 1);
            if (instruction.Opcode() != IrOpcode::SharedAtomicFMin32 && instruction.Opcode() != IrOpcode::SharedAtomicFMax32) return SharedNext(instruction, old, half);
            return "aps5_fminmax(" + old + ", " + Arg(instruction, 1) + ", " + (instruction.Opcode() == IrOpcode::SharedAtomicFMax32 ? "true" : "false") + ", " + (memory.flushDenormals ? "true" : "false") + ")";
        });
        const auto apply = [&](std::uint32_t which, const std::string& result) {
            const auto address = halves == 2u ? HalfArg(instruction, 0, which) : Arg(instruction, 0);
            const auto index = "v" + Decimal(Number(instruction)) + "_f" + Decimal(which);
            Line("const uint " + index + " = " + (memory.offset == 0u ? address : "(" + address + " + " + Hex(memory.offset) + ")") + " >> 2u;");
            Line("if (" + index + " < " + Hex(ldsDwords) + ") {");
            ++indent;
            SharedUpdateCall(instruction, index, which, result);
            --indent;
            Line("}");
        };
        if (!LaneOrderedShared(instruction)) {
            if (instruction.HasUses()) Line(Declare(instruction) + " = 0u;");
            Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
            ++indent;
            apply(half, instruction.HasUses() ? Name(instruction) : std::string());
            --indent;
            Line("}");
            return;
        }
        if (halves == 1u && program.WaveSize() > target.subgroupSize) throw MslNotYet("lane-ordered LDS atomic on a wave wider than the host subgroup");
        if (half != 0u) return;
        usesLane = true;
        const auto p = "v" + Decimal(Number(instruction)) + "_o";
        for (std::uint32_t which = 0; which < halves; ++which) {
            const auto result = HalfName(instruction, which);
            if (declared.insert(result).second) declarations.push_back("uint " + result + ";");
            if (!masksWrites) Line(result + " = 0u;");
            Line("bool " + p + "n" + Decimal(which) + " = " + (halves == 2u ? HalfArg(instruction, instruction.ArgumentCount() - 1u, which) : Arg(instruction, instruction.ArgumentCount() - 1u)) + ";");
        }
        Line("while (simd_any(" + std::string(halves == 2u ? "(" + p + "n0 || " + p + "n1)" : p + "n0") + ")) {");
        ++indent;
        Line("const uint " + p + "low = uint(static_cast<ulong>(static_cast<simd_vote::vote_t>(simd_ballot(" + p + "n0))));");
        if (halves == 2u) {
            Line("const uint " + p + "high = uint(static_cast<ulong>(static_cast<simd_vote::vote_t>(simd_ballot(" + p + "n1))));");
            Line("const uint " + p + "leader = " + p + "low != 0u ? ctz(" + p + "low) : ctz(" + p + "high) + 32u;");
        } else {
            Line("const uint " + p + "leader = ctz(" + p + "low);");
        }
        for (std::uint32_t which = 0; which < halves; ++which) {
            Line("if (" + p + "n" + Decimal(which) + " && " + (which == 0u ? "aps5_lane" : "(aps5_lane + 32u)") + " == " + p + "leader) {");
            ++indent;
            apply(which, HalfName(instruction, which));
            Line(p + "n" + Decimal(which) + " = false;");
            --indent;
            Line("}");
        }
        Line(LdsText(waveLdsBarrier));
        --indent;
        Line("}");
    }

    void Float64(const IrValue& instruction) {
        float64 = true;
        std::vector<std::string> arguments;
        for (std::size_t index = 0; index < instruction.ArgumentCount(); ++index) arguments.push_back(Arg(instruction, index));
        Define(instruction, MslFloat64(instruction.Opcode(), arguments));
    }

    void DataCounter(const IrValue& instruction) {
        CrossLane();
        if (half != 0u) return;
        const auto& memory = Memory(instruction);
        const bool ordered = IsMslOrderedDataCounter(instruction.Opcode());
        MslDataCounterOperands operands;
        operands.prefix = "v" + Decimal(instruction.Id()) + "_d";
        operands.ballot = WaveBallot(instruction, 1);
        operands.lane = singleLaneHost ? std::string("0u") : std::string("aps5_lane");
        operands.laneMask = Hex(singleLaneHost ? 0u : target.subgroupSize - 1u);
        operands.singleLane = singleLaneHost;
        usesLane |= !singleLaneHost;
        if (ordered) {
            for (std::uint32_t which = 0; which < halves; ++which) operands.amounts.push_back(HalfArg(instruction, 4, which));
        }
        if (memory.kind == ResourceKind::Gds) {
            const auto binding = UseBinding(RuntimeAbi::Binding::Gds, 0u);
            operands.words = "APS5_BUFFER_0_" + binding + "(0)";
            operands.length = "uint(APS5_BUFFER_BYTES_0_" + binding + "(0) >> 2u)";
            operands.addressSpace = "device";
            if (ordered) {
                operands.index = Hex(memory.offset >> 2u);
            } else {
                const auto base = Arg(instruction, 0);
                operands.index = "((" + base + " >> 16u) + " + Hex(memory.offset) + ") >> 2u";
                operands.condition = "(" + base + " & 0xffffu) != 0u";
            }
        } else {
            static_cast<void>(LdsAddress(instruction));
            operands.words = "&aps5_lds[0]";
            operands.length = Hex(ldsDwords);
            operands.addressSpace = privateLds ? "thread" : LdsSpace();
            operands.index = Hex(memory.offset >> 2u);
        }
        if (pixelStage && memory.kind != ResourceKind::Gds) {
            operands.condition.clear();
        } else if (pixelStage) {
            operands.condition += (operands.condition.empty() ? "" : " && ") + PixelWrites();
        } else if (masksWrites) {
            const auto stopped = halves == 2u ? "((" + operands.prefix + "f & 32u) != 0u ? " + Faulted(1u) + " : " + Faulted(0u) + ")" : Faulted(0u);
            operands.condition += (operands.condition.empty() ? "!" : " && !") + stopped;
        }
        for (const auto& line : MslDataCounter(instruction.Opcode(), operands)) Line(line);
        for (std::uint32_t which = 0; which < halves; ++which) {
            const auto result = HalfName(instruction, which);
            if (declared.insert(result).second) declarations.push_back("uint " + result + ";");
            Line(result + " = " + (which == 0u ? MslDataCounterResult(operands) : HalfName(instruction, 0u)) + ";");
        }
    }

    void SharedAtomic64(const IrValue& instruction) {
        const auto address = LdsAddress(instruction);
        if (!privateLds && !requirements.ldsLock) throw std::runtime_error("MSL emitter: a 64-bit LDS atomic in a program without the workgroup lock");
        atomics64 = true;
        const auto opcode = instruction.Opcode();
        const auto name = Name(instruction);
        const auto index = name + "_i";
        const auto count = instruction.ArgumentCount();
        const MslAtomic64Operands operands{Qword(instruction, count - 2u), IsMslCompareSwap64(opcode) ? Qword(instruction, count - 3u) : std::string(), Memory(instruction).flushDenormals};
        const auto word = [&](const char* step) { return (privateLds ? std::string("&aps5_lds[") : LdsAtomic() + "(&aps5_lds[") + index + step + (privateLds ? "]" : "])"); };
        Line(Declare(instruction) + " = uint2(0u);");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        Line("const uint " + index + " = " + address + " >> 2u;");
        Line("if (" + index + " + 1u < " + Hex(ldsDwords) + ") {");
        ++indent;
        Line("if ((" + index + " & 1u) != 0u) {");
        Line("    aps5_bda_fault(" + FaultState() + ", " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::Unaligned)) + "u, ulong(" + index + " << 2u), 8u, " + Pc(instruction) + ");");
        Line("} else {");
        ++indent;
        const auto statement = name + " = " + MslAtomic64Words(opcode, word(""), word(" + 1u"), operands) + ";";
        if (privateLds) Line(statement);
        else LockedLds(name + "_", statement);
        --indent;
        Line("}");
        --indent;
        Line("}");
        --indent;
        Line("}");
    }

    void GdsAtomic(const IrValue& instruction, const std::string& operation, bool isSigned) {
        const auto name = instruction.HasUses() ? Name(instruction) : "s" + Decimal(Number(instruction)) + (halves == 2u ? "_h" + Decimal(half) : std::string());
        const auto binding = UseBinding(RuntimeAbi::Binding::Gds, 0u);
        const auto offset = Memory(instruction).offset;
        const auto index = name + "_i";
        const auto value = Arg(instruction, instruction.ArgumentCount() - 2u);
        auto condition = Arg(instruction, instruction.ArgumentCount() - 1u) + " && " + index + " < uint(APS5_BUFFER_BYTES_0_" + binding + "(0) >> 2u)";
        if (pixelStage) condition += " && " + PixelWrites();
        else if (masksWrites) condition += " && !" + Faulted(half);
        if (instruction.HasUses()) Line(Declare(instruction) + " = 0u;");
        Line("const uint " + index + " = (" + Arg(instruction, 0) + " + " + Hex(offset) + ") >> 2u;");
        Line("if (" + condition + ") {");
        ++indent;
        const std::string type = isSigned ? "atomic_int" : "atomic_uint";
        const auto call = operation + "(reinterpret_cast<device " + type + "*>(APS5_BUFFER_0_" + binding + "(0) + " + index + "), " + (isSigned ? "as_type<int>(" + value + ")" : value) + ", memory_order_relaxed)";
        Line((instruction.HasUses() ? name + " = " : std::string()) + (isSigned ? "as_type<uint>(" + call + ")" : call) + ";");
        if (!AtomicBarrierDisabled()) Line(DeviceAtomicFence());
        --indent;
        Line("}");
    }

    void SharedAtomic(const IrValue& instruction) {
        const auto reduction = SharedReduction(instruction.Opcode());
        if (!reduction) throw MslNotYet("opcode " + std::string(IrOpcodeName(instruction.Opcode())));
        const auto& memory = Memory(instruction);
        if (memory.kind == ResourceKind::Gds) return GdsAtomic(instruction, reduction->atomic, reduction->isSigned);
        const auto privateAddress = LdsAddress(instruction);
        if (privateLds) return PrivateSharedUpdate(instruction, privateAddress, [&](const std::string& old) {
            const auto value = Arg(instruction, instruction.ArgumentCount() - 2u);
            return instruction.Opcode() == IrOpcode::SharedAtomicISub32 ? "(" + old + " - " + value + ")" : Combine(*reduction, old, value);
        });
        const bool laneOrdered = LaneOrderedShared(instruction);
        if (!laneOrdered) {
            const auto name = Name(instruction);
            const auto index = name + "_i";
            if (instruction.HasUses()) Line(Declare(instruction) + " = 0u;");
            Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
            ++indent;
            Line("const uint " + index + " = " + LdsAddress(instruction) + " >> 2u;");
            Line("if (" + index + " < " + Hex(ldsDwords) + ") {");
            ++indent;
            LdsAtomicStatement(index, std::string(instruction.HasUses() ? name + " = " : "") + SharedAtomicCall(*reduction, index, Arg(instruction, instruction.ArgumentCount() - 2u)) + ";");
            --indent;
            Line("}");
            --indent;
            Line("}");
            return;
        }
        if (halves == 1u && program.WaveSize() > target.subgroupSize) throw MslNotYet("lane-ordered LDS atomic on a wave wider than the host subgroup");
        if (half != 0u) return;
        usesLane = true;
        const auto base = "v" + Decimal(Number(instruction));
        const auto p = base + "_o";
        const auto identity = Hex(reduction->identity);
        const auto memoryOffset = memory.offset;
        for (std::uint32_t which = 0; which < halves; ++which) {
            const auto result = HalfName(instruction, which);
            if (declared.insert(result).second) declarations.push_back("uint " + result + ";");
            if (!masksWrites) Line(result + " = 0u;");
            const auto address = HalfArg(instruction, 0, which);
            Line("const uint " + p + "i" + Decimal(which) + " = " + (memoryOffset == 0u ? address : "(" + address + " + " + Hex(memoryOffset) + ")") + " >> 2u;");
            Line("const uint " + p + "v" + Decimal(which) + " = " + HalfArg(instruction, instruction.ArgumentCount() - 2u, which) + ";");
            Line("bool " + p + "n" + Decimal(which) + " = " + HalfArg(instruction, instruction.ArgumentCount() - 1u, which) + " && " + p + "i" + Decimal(which) + " < " + Hex(ldsDwords) + ";");
        }
        const auto pendingAny = halves == 2u ? "(" + p + "n0 || " + p + "n1)" : p + "n0";
        Line("while (simd_any(" + pendingAny + ")) {");
        ++indent;
        Line("const uint " + p + "low = uint(static_cast<ulong>(static_cast<simd_vote::vote_t>(simd_ballot(" + p + "n0))));");
        if (halves == 2u) {
            Line("const uint " + p + "high = uint(static_cast<ulong>(static_cast<simd_vote::vote_t>(simd_ballot(" + p + "n1))));");
            Line("const bool " + p + "lh = " + p + "low == 0u;");
            Line("const uint " + p + "leader = (" + p + "lh ? ctz(" + p + "high) : ctz(" + p + "low)) & " + Hex(target.subgroupSize - 1u) + ";");
            Line("const uint " + p + "address = " + p + "lh ? simd_shuffle(" + p + "i1, ushort(" + p + "leader)) : simd_shuffle(" + p + "i0, ushort(" + p + "leader));");
        } else {
            Line("const uint " + p + "leader = ctz(" + p + "low) & " + Hex(target.subgroupSize - 1u) + ";");
            Line("const uint " + p + "address = simd_shuffle(" + p + "i0, ushort(" + p + "leader));");
        }
        const char* reduce[] = {"simd_sum", "simd_min", "simd_max", "simd_and", "simd_or", "simd_xor"};
        for (std::uint32_t which = 0; which < halves; ++which) {
            const auto w = Decimal(which);
            Line("const bool " + p + "m" + w + " = " + p + "n" + w + " && " + p + "i" + w + " == " + p + "address;");
            Line("const uint " + p + "k" + w + " = " + p + "m" + w + " ? " + p + "v" + w + " : " + identity + ";");
            const auto reduceKind = reduction->kind;
            const auto reduceCall = [&](const std::string& value) {
                if ((reduceKind == 1 || reduceKind == 2) && reduction->isSigned) return "as_type<uint>(" + std::string(reduce[reduceKind]) + "(as_type<int>(" + value + ")))";
                return std::string(reduce[reduceKind]) + "(" + value + ")";
            };
            Line("const uint " + p + "t" + w + " = " + reduceCall(p + "k" + w) + ";");
            if (reduceKind == 0) {
                Line("const uint " + p + "e" + w + " = simd_prefix_exclusive_sum(" + p + "k" + w + ");");
            } else {
                Line("uint " + p + "e" + w + " = " + p + "k" + w + ";");
                for (std::uint32_t delta = 1; delta < target.subgroupSize; delta <<= 1u) {
                    Line("{ const uint up = simd_shuffle_up(" + p + "e" + w + ", ushort(" + Decimal(delta) + ")); if (aps5_lane >= " + Decimal(delta) + "u) " + p + "e" + w + " = " + Combine(*reduction, "up", p + "e" + w) + "; }");
                }
                Line(p + "e" + w + " = aps5_lane == 0u ? " + identity + " : simd_shuffle_up(" + p + "e" + w + ", ushort(1));");
            }
        }
        const auto sum = halves == 2u ? Combine(*reduction, p + "t0", p + "t1") : p + "t0";
        const auto leaderPending = halves == 2u ? "(" + p + "lh ? " + p + "n1 : " + p + "n0)" : p + "n0";
        Line("uint " + p + "own = 0u;");
        Line("if (" + leaderPending + " && aps5_lane == " + p + "leader) " + p + "own = " + SharedAtomicCall(*reduction, p + "address", sum) + ";");
        Line("const uint " + p + "old = simd_shuffle(" + p + "own, ushort(" + p + "leader));");
        for (std::uint32_t which = 0; which < halves; ++which) {
            const auto w = Decimal(which);
            const auto prefix = which == 0u ? p + "e0" : Combine(*reduction, p + "t0", p + "e1");
            const auto returned = instruction.Opcode() == IrOpcode::SharedAtomicISub32 ? "(" + p + "old - " + prefix + ")" : Combine(*reduction, p + "old", prefix);
            Line("if (" + p + "m" + w + ") " + HalfName(instruction, which) + " = " + returned + ";");
            Line(p + "n" + w + " = " + p + "n" + w + " && !" + p + "m" + w + ";");
        }
        --indent;
        Line("}");
        Line(LdsFence());
    }

    void SharedStore(const IrValue& instruction, std::uint32_t components) {
        const auto active = Arg(instruction, instruction.ArgumentCount() - 1u);
        const auto name = "s" + Decimal(Number(instruction)) + (halves == 2u ? "_h" + Decimal(half) : std::string());
        Line("if (" + active + ") {");
        ++indent;
        const auto [address, words, limit] = SharedWordAccess(instruction, name, 32u);
        Line("const uint " + name + "_a = " + address + ";");
        for (std::uint32_t component = 0; component < components; ++component) {
            const auto index = name + "_i" + Decimal(component);
            Line("const uint " + index + " = " + (component == 0u ? name + "_a" : "(" + name + "_a + " + Hex(component * 4u) + ")") + " >> 2u;");
            Line("if (" + index + " < " + limit + ") " + words + "[" + index + "] = " + Arg(instruction, components == 1u ? instruction.ArgumentCount() - 2u : component + 1u) + ";");
        }
        --indent;
        Line("}");
    }

    bool NativeHalf() const {
        const auto supported = [&](std::uint32_t capability) { return std::ranges::find(target.supportedCapabilities, capability) != target.supportedCapabilities.end(); };
        return supported(DeviceFeature::Float16) && supported(DeviceFeature::RoundingModeRTE) && (supported(DeviceFeature::DenormPreserve) || target.fusedExactArithmetic);
    }

    bool NarrowHalfNans() const {
        return NativeHalf() && target.float16NarrowNans;
    }

    static bool NarrowHalfField(const IrValue& half) {
        const IrValue* value = half.Resolve();
        while (value->Opcode() == IrOpcode::BitCastF16U16 || value->Opcode() == IrOpcode::ConvertU16U32) value = value->Argument(0)->Resolve();
        if (value->Opcode() != IrOpcode::BitFieldUExtract && value->Opcode() != IrOpcode::BitFieldSExtract) return false;
        const IrValue* count = value->Argument(2)->Resolve();
        return !count->HasImmediate() || count->ImmediateU32() < 16u;
    }

    static bool OnlyCompared(const IrValue& value) {
        return std::ranges::all_of(value.Uses(), [](const IrValue* user) {
            switch (user->Opcode()) {
            case IrOpcode::FPOrdEqual32:
            case IrOpcode::FPUnordEqual32:
            case IrOpcode::FPOrdNotEqual32:
            case IrOpcode::FPUnordNotEqual32:
            case IrOpcode::FPOrdLessThan32:
            case IrOpcode::FPUnordLessThan32:
            case IrOpcode::FPOrdGreaterThan32:
            case IrOpcode::FPUnordGreaterThan32:
            case IrOpcode::FPOrdLessThanEqual32:
            case IrOpcode::FPUnordLessThanEqual32:
            case IrOpcode::FPOrdGreaterThanEqual32:
            case IrOpcode::FPUnordGreaterThanEqual32:
            case IrOpcode::FPIsNan32: return true;
            case IrOpcode::FPAbs32:
            case IrOpcode::FPNeg32:
            case IrOpcode::Identity: return OnlyCompared(*user);
            default: return false;
            }
        });
    }

    std::string WidenHalf(const IrValue& instruction, const std::string& bits) const {
        if (NarrowHalfField(*instruction.Argument(0)) || !target.float16DenormPreserve) return "aps5_f16_decoded(" + bits + ")";
        const auto hardware = "float(as_type<half2>(" + bits + ").x)";
        if (instruction.Flags<FloatConvertFlags>().nanPayloadUnused || OnlyCompared(instruction) || target.float16WidenNans) return hardware;
        return "(isnan(" + hardware + ") ? as_type<float>((as_type<uint>(as_type<int>(" + bits + " << 16u) >> 3)) | 0x7f800000u) : " + hardware + ")";
    }

    void NanPropagate(const IrValue& instruction) {
        const auto flags = instruction.Argument(1)->Resolve()->ImmediateU32();
        const bool quiet = (flags & 1u) != 0u;
        const auto count = flags >> 1u;
        if (count > 3u) throw std::runtime_error("MSL emitter: NaN propagation with more than three sources");
        const auto name = Name(instruction);
        const auto isNan = [](const std::string& bits) { return "((" + bits + " & 0x7fffffffu) > 0x7f800000u)"; };
        const auto mayBeNan = [&](std::uint32_t index) {
            const IrValue* source = instruction.Argument(3u + index)->Resolve();
            return !source->HasImmediate() || (source->ImmediateU32() & 0x7fffffffu) > 0x7f800000u;
        };
        Line("const uint " + name + "_b = as_type<uint>(" + Arg(instruction, 0) + ");");
        bool anySource = false;
        for (std::uint32_t index = 0; index < count; ++index) anySource = anySource || mayBeNan(index);
        if (!anySource) return Define(instruction, "as_type<float>(" + isNan(name + "_b") + " ? 0xffc00000u : " + name + "_b)");
        const IrValue* addendGuard = instruction.Argument(2)->Resolve();
        const bool guardedAddend = count == 3u && !(addendGuard->HasImmediate() && !addendGuard->ImmediateBool());
        const auto resolved = [&](std::uint32_t index) { return instruction.Argument(3u + index)->Resolve(); };
        const auto repeatsEarlier = [&](std::uint32_t index) {
            for (std::uint32_t earlier = 0; earlier < index; ++earlier) {
                if (resolved(earlier) == resolved(index) || (resolved(earlier)->HasImmediate() && resolved(index)->HasImmediate() && resolved(earlier)->ImmediateU32() == resolved(index)->ImmediateU32())) return true;
            }
            return false;
        };
        std::string propagated = "0xffc00000u";
        for (auto index = count; index-- > 0u;) {
            if (!mayBeNan(index) || repeatsEarlier(index)) continue;
            const IrValue* source = resolved(index);
            const auto sourceBits = source->HasImmediate() ? Hex(source->ImmediateU32()) : "as_type<uint>(" + Arg(instruction, 3u + index) + ")";
            auto selected = isNan(sourceBits);
            if (guardedAddend && index == 2u) selected = "(" + selected + " && !" + Arg(instruction, 2) + ")";
            propagated = "(" + selected + " ? " + sourceBits + " : " + propagated + ")";
        }
        if (quiet) propagated = "(" + propagated + " | 0x00400000u)";
        Define(instruction, "as_type<float>(" + isNan(name + "_b") + " ? " + propagated + " : " + name + "_b)");
    }

    void LdsSubwordStore(const IrValue& instruction, std::uint32_t bits) {
        const auto address = LdsAddress(instruction);
        const auto active = Arg(instruction, 2);
        const auto name = "s" + Decimal(Number(instruction)) + (halves == 2u ? "_h" + Decimal(half) : std::string());
        ldsParts = ldsParts || !privateLds;
        Line("if (" + active + ") {");
        ++indent;
        Line("const uint " + name + "_a = " + address + ";");
        Line("const uint " + name + "_i = " + name + "_a >> 2u;");
        Line("if (" + name + "_i < " + Hex(ldsDwords) + ") {");
        ++indent;
        if (privateLds) {
            const auto mask = Hex(bits == 8u ? 0xffu : 0xffffu);
            Line("const uint " + name + "_b = (" + name + "_a & 3u) << 3u;");
            Line("aps5_lds[" + name + "_i] = (aps5_lds[" + name + "_i] & ~(" + mask + " << " + name + "_b)) | ((" + Arg(instruction, 1) + " & " + mask + ") << " + name + "_b);");
        } else {
            Line("aps5_lds_store_part(aps5_lds, " + name + "_a, " + Arg(instruction, 1) + ", " + Decimal(bits) + "u);");
            Line(LdsFence());
        }
        --indent;
        Line("}");
        --indent;
        Line("}");
    }

    void ReadConstBufferAddress(const IrValue& instruction, const IrValue& handle) {
        if (!dma) throw std::runtime_error("MSL emitter: a scalar buffer through a GPU descriptor in a program without BDA access");
        const auto word1 = GcnGuestShaders() ? "(" + Arg(handle, 1) + " & " + Hex(GcnBufferWord1Mask) + ")" : Arg(handle, 1);
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        const auto start = Arg(instruction, 1);
        const auto probe = BdaByteReads() ? std::string("false") : std::string("true");
        Line(Declare(instruction) + " = 0u;");
        Line("{");
        ++indent;
        Line("const ulong " + prefix + "base = ulong(" + Arg(handle, 0) + ") | (ulong(" + word1 + " & 0xffffu) << 32u);");
        Line("const uint " + prefix + "stride = extract_bits(" + word1 + ", 16u, 14u);");
        Line("const uint " + prefix + "records = " + Arg(handle, 2) + ";");
        Line("const ulong " + prefix + "size = " + prefix + "stride == 0u ? ulong(" + prefix + "records) : ulong(" + prefix + "stride) * ulong(" + prefix + "records);");
        Line("const uint " + prefix + "limit = uint(min(" + prefix + "size, 0x100000000ul) >> 2u);");
        Line("const uint " + prefix + "address = " + start + " + " + Hex(Memory(instruction).offset) + ";");
        Line("const uint " + prefix + "byte = " + prefix + "address & 0xfffffffcu;");
        Line("if (" + prefix + "address >= " + start + " && " + prefix + "base != 0ul && (" + prefix + "byte >> 2u) < " + prefix + "limit) {");
        ++indent;
        Line("const ulong " + prefix + "a = aps5_bda_move(aps5_b, " + prefix + "base, ulong(" + prefix + "byte), false, " + Pc(instruction) + ", aps5_stop);");
        Line("if (!aps5_stop) " + name + " = aps5_bda_read(aps5_b, " + prefix + "a, 0u, 1u, " + Pc(instruction) + ", false, " + probe + ", aps5_stop).x;");
        StopCheckpoint();
        --indent;
        Line("}");
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    bool ByteStores(const MemoryInfo& memory) const {
        const bool capable = std::ranges::find(target.supportedCapabilities, DeviceFeature::StorageBuffer8BitAccess) != target.supportedCapabilities.end();
        return capable && !(target.coherentBufferAtomics && memory.coherent);
    }

    std::string WriteBuffer(const MemoryInfo& memory, const std::string& prefix, const std::string& address, const std::string& value, std::uint32_t bits) const {
        if (bits == 32u) return "aps5_write_dword(" + prefix + "b, " + address + ", " + value + ");";
        if (bits != 8u && bits != 16u) throw std::runtime_error("MSL emitter: a buffer store of " + Decimal(bits) + " bits");
        return "aps5_write_bits(" + prefix + "b, " + address + ", " + value + ", " + Decimal(bits) + "u, " + (ByteStores(memory) ? "true" : "false") + ");";
    }

    void FormattedStoreComponents(const IrValue& instruction, const MemoryInfo& memory, const BufferFormatInfo& info, std::uint32_t components, const std::string& base, const std::string& prefix, const std::string& data, const GpuAccess* gpu = nullptr) {
        if (info.componentCount == 0u || info.componentCount > 4u) throw std::runtime_error("MSL emitter: a buffer format has no components");
        std::string inBounds = "true";
        std::string addresses[4];
        for (std::uint32_t component = 0; component < info.componentCount; ++component) {
            addresses[component] = prefix + "a" + Decimal(component);
            const auto bytes = info.packedBitfield ? 4u : info.componentBits[component] / 8u;
            Line("const uint2 " + addresses[component] + " = aps5_byte_address(" + base + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + GetFormatComponentByteOffset(info, component)) + ", " + Arg(instruction, 3) + ", " + Decimal(bytes) + "u);");
            inBounds = "(" + inBounds + " && " + addresses[component] + ".y != 0u)";
            if (gpu != nullptr) {
                Line("ulong " + prefix + "g" + Decimal(component) + " = 0ul;");
                Line("if (!aps5_stop) " + prefix + "g" + Decimal(component) + " = aps5_bda_move(aps5_b, " + base + "base, ulong(" + addresses[component] + ".x), false, " + gpu->pc + ", aps5_stop);");
            }
        }
        const auto write = [&](std::uint32_t component, const std::string& value, std::uint32_t bits) {
            if (gpu == nullptr) return Line(WriteBuffer(memory, base, addresses[component] + ".x", value, bits));
            WriteGuest(prefix + "g" + Decimal(component), value, bits / 8u, *gpu);
        };
        Line("if (" + std::string(gpu != nullptr ? "!aps5_stop && " : "") + inBounds + ") {");
        ++indent;
        std::string packed = "0u";
        for (std::uint32_t component = 0; component < info.componentCount; ++component) {
            const auto value = components == 1u ? data : data + "." + "xyzw"[component];
            const auto encoded = component >= components ? std::string("0u") : memory.d16 ? D16StoreComponent(info, component, value) : FormatStoreComponent(info, component, value);
            if (info.packedBitfield) {
                packed = "(" + packed + " | ((" + encoded + " & " + Hex((1u << info.componentBits[component]) - 1u) + ") << " + Decimal(info.componentBitOffset[component]) + "u))";
            } else {
                write(component, encoded, info.componentBits[component]);
            }
        }
        if (info.packedBitfield) write(0u, packed, 32u);
        --indent;
        Line("}");
    }

    void FormattedStore(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t components) {
        CheckBuffer(instruction, memory, false, true);
        halfComponents |= memory.d16;
        formatsBuffers = true;
        storesImages = true;
        const auto prefix = "s" + Name(instruction) + "_";
        const auto data = Arg(instruction, instruction.ArgumentCount() - 2u);
        Line("if (" + FormattedAccess(instruction, memory) + ") {");
        ++indent;
        Line(BufferSetup(instruction, memory, prefix));
        Line("if (" + prefix + "d.valid) {");
        ++indent;
        if (memory.typed) {
            const auto info = GetFormatInfo(DecodeTBufferFormat(memory.dataFormat, memory.numberFormat));
            if (info.type == FormatComponentType::Unknown) throw std::runtime_error("MSL emitter: a typed buffer access has an invalid format");
            FormattedStoreComponents(instruction, memory, info, components, prefix, prefix, data);
        } else {
            constexpr auto count = static_cast<std::uint32_t>(IrBufferFormat::Format32_32_32_32Float);
            Line("switch (" + FoldedField(prefix + "word3", 12u, 7u) + ") {");
            for (std::uint32_t index = 1; index <= count; ++index) {
                Line("case " + Decimal(index) + "u: {");
                ++indent;
                FormattedStoreComponents(instruction, memory, GetFormatInfo(static_cast<IrBufferFormat>(index)), components, prefix, prefix + "f" + Decimal(index) + "_", data);
                Line("break;");
                --indent;
                Line("}");
            }
            Line("default: break;");
            Line("}");
        }
        --indent;
        Line("}");
        --indent;
        Line("}");
    }

    void BufferStore(const IrValue& instruction, std::uint32_t components) {
        const auto& memory = Memory(instruction);
        if (memory.gpuDescriptor) return GpuBufferStore(instruction, memory, components);
        if (memory.formatted) return FormattedStore(instruction, memory, components);
        CheckBuffer(instruction, memory, components == 1u);
        const auto prefix = "s" + Name(instruction) + "_";
        const auto data = Arg(instruction, instruction.ArgumentCount() - 2u);
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        Line("    " + BufferSetup(instruction, memory, prefix));
        for (std::uint32_t component = 0; component < components; ++component) {
            const auto address = prefix + "a" + Decimal(component);
            const auto value = components == 1u ? data : data + "." + "xyzw"[component];
            Line("    const uint2 " + address + " = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + component * 4u) + ", " + Arg(instruction, 3) + ", " + Decimal(memory.dataBits / 8u) + "u);");
            Line("    if (" + address + ".y != 0u) " + WriteBuffer(memory, prefix, address + ".x", value, memory.dataBits));
        }
        Line("}");
    }

    static bool BdaByteReads() {
        static const bool forced = std::getenv("APS5_BDA_BYTE_READS") != nullptr;
        return forced;
    }

    static bool AtomicBarrierDisabled() {
        static const bool disabled = std::getenv("APS5_NO_ATOMIC_BARRIER") != nullptr;
        return disabled;
    }

    std::string Faulted(std::uint32_t which) const {
        return "aps5_faulted_h" + Decimal(which);
    }

    void TessellationGet(const IrValue& instruction) {
        if (tess.stage == MslTessellation::Stage::None) throw std::runtime_error("MSL emitter: a tessellation attribute read outside a tessellation stage");
        const auto kind = static_cast<TessellationAttribute>(instruction.Argument(0)->Resolve()->ImmediateU32());
        if (barriersLeft != 0u && (kind == TessellationAttribute::ControlOutput || kind == TessellationAttribute::PatchOutput || kind == TessellationAttribute::ControlShared)) throw MslNotYet("a tessellation control program that reads control-point or patch outputs before its last barrier");
        const auto access = MslTessellation::Access(tess, instruction, [&](const IrValue& value) { return value.HasImmediate() ? Literal(value) : Name(value); });
        const auto predicate = Arg(instruction, 2);
        Define(instruction, predicate == "true" ? access : "(" + predicate + " ? " + access + " : 0u)");
    }

    void TessellationSet(const IrValue& instruction) {
        if (tess.stage == MslTessellation::Stage::None) throw std::runtime_error("MSL emitter: a tessellation attribute write outside a tessellation stage");
        const auto kind = static_cast<TessellationAttribute>(instruction.Argument(0)->Resolve()->ImmediateU32());
        const auto value = Arg(instruction, 2);
        const auto store = kind == TessellationAttribute::Factor ? MslTessellation::FactorStore(tess, instruction, value) : MslTessellation::Access(tess, instruction, [&](const IrValue& operand) { return operand.HasImmediate() ? Literal(operand) : Name(operand); }) + " = " + value + ";";
        auto condition = Arg(instruction, 3);
        if (condition == "true") condition.clear();
        if (barriersLeft != 0u) condition = condition.empty() ? std::string("aps5_owner") : "aps5_owner && " + condition;
        Line(condition.empty() ? store : "if (" + condition + ") " + store);
    }

    void TessellationBarrier() {
        if (half != 0u) return;
        if (indent != 1u || !loops.empty()) throw MslNotYet("a tessellation control barrier inside a condition or loop of the text");
        if (barriersLeft == 0u) throw std::runtime_error("MSL emitter: more tessellation control barriers than counted");
        Line("threadgroup_barrier(mem_flags::mem_device | mem_flags::mem_threadgroup);");
        if (--barriersLeft == 0u) Line("if (!aps5_owner) return;");
    }

    const char* StageReturn() const {
        if (tess.stage == MslTessellation::Stage::Local || tess.stage == MslTessellation::Stage::Control) return "return";
        return vertexStage ? "APS5_VERTEX_RETURN" : pixelStage ? "APS5_PIXEL_RETURN" : "return";
    }

    void StopCheckpoint() {
        if (inContinue) {
            Line("aps5_stop = false;");
            return;
        }
        if (!masksWrites) Line(pixelStage ? std::string("if (aps5_stop) { discard_fragment(); return aps5_out; }") : "if (aps5_stop) " + std::string(StageReturn()) + ";");
    }

    void FoldStop(const IrValue& instruction) {
        if (!faults || !masksWrites || inContinue) return;
        if (Shared(instruction) && halves == 2u) {
            Line(Faulted(0u) + " = " + Faulted(0u) + " || aps5_stop;");
            Line(Faulted(1u) + " = " + Faulted(1u) + " || aps5_stop;");
        } else {
            Line(Faulted(half) + " = " + Faulted(half) + " || aps5_stop;");
        }
        Line("aps5_stop = false;");
    }

    static bool BufferAtomicOpcode(IrOpcode opcode) {
        if (IsMslAtomic64(opcode)) return BufferAccessOf(opcode) == BufferAccess::Atomic;
        switch (opcode) {
        case IrOpcode::BufferAtomicInc32:
        case IrOpcode::BufferAtomicDec32:
        case IrOpcode::BufferAtomicUSubSat32:
        case IrOpcode::BufferAtomicFCmpSwap32:
        case IrOpcode::BufferAtomicCmpSwap32:
        case IrOpcode::BufferAtomicSwap32:
        case IrOpcode::BufferAtomicIAdd32:
        case IrOpcode::BufferAtomicISub32:
        case IrOpcode::BufferAtomicSMin32:
        case IrOpcode::BufferAtomicUMin32:
        case IrOpcode::BufferAtomicSMax32:
        case IrOpcode::BufferAtomicUMax32:
        case IrOpcode::BufferAtomicAnd32:
        case IrOpcode::BufferAtomicOr32:
        case IrOpcode::BufferAtomicXor32:
        case IrOpcode::BufferAtomicFMin32:
        case IrOpcode::BufferAtomicFMax32: return true;
        default: return false;
        }
    }

    static std::uint32_t BufferStoreComponents(IrOpcode opcode) {
        switch (opcode) {
        case IrOpcode::StoreBufferU8:
        case IrOpcode::StoreBufferU16:
        case IrOpcode::StoreBufferU32: return 1u;
        case IrOpcode::StoreBufferU32x2: return 2u;
        case IrOpcode::StoreBufferU32x3: return 3u;
        case IrOpcode::StoreBufferU32x4: return 4u;
        default: return 0u;
        }
    }

    static bool AppendIndexTerms(const IrValue* value, std::int64_t& constant, std::vector<const IrValue*>& terms, std::uint32_t depth) {
        value = value->Resolve();
        if (value->HasImmediate() && value->Type() == IrType::U32) {
            constant += static_cast<std::int32_t>(value->ImmediateU32());
            return true;
        }
        if (value->Opcode() == IrOpcode::IAdd32 && value->ArgumentCount() == 2u && depth < 32u) return AppendIndexTerms(value->Argument(0), constant, terms, depth + 1u) && AppendIndexTerms(value->Argument(1), constant, terms, depth + 1u);
        terms.push_back(value);
        return true;
    }

    std::vector<MslAppendOutput> AppendOutputs() const {
        struct Candidate {
            const IrValue* counter = nullptr;
            std::vector<const IrValue*> terms;
            std::vector<MslAppendStore> stores;
            bool valid = true;
        };
        std::map<std::uint32_t, Candidate> records;
        std::set<std::uint32_t> written;
        for (const auto* block : program.BlockOrder()) {
            for (const auto* instruction : block->Instructions()) {
                const auto opcode = instruction->Opcode();
                if (!WritesGuestMemory(opcode) || opcode == IrOpcode::ImageWrite || opcode == IrOpcode::GuestAcquire || opcode == IrOpcode::GuestRelease || SharedAccessOf(opcode) != SharedAccess::None) continue;
                if (BufferAtomicOpcode(opcode)) {
                    const auto& memory = Memory(*instruction);
                    if (memory.kind != ResourceKind::Buffer || memory.gpuDescriptor) return {};
                    written.insert(memory.resource);
                    continue;
                }
                const auto components = BufferStoreComponents(opcode);
                if (components == 0u) return {};
                const auto& memory = Memory(*instruction);
                if (memory.kind != ResourceKind::Buffer || memory.gpuDescriptor) return {};
                const IrValue* offset = instruction->Argument(2)->Resolve();
                const IrValue* soffset = instruction->Argument(3)->Resolve();
                std::int64_t constant = 0;
                std::vector<const IrValue*> terms;
                if (memory.d16 || !offset->HasImmediate() || !soffset->HasImmediate() || !AppendIndexTerms(instruction->Argument(1), constant, terms, 0u)) {
                    written.insert(memory.resource);
                    continue;
                }
                const auto counter = std::ranges::find_if(terms, [](const IrValue* term) { return term->Opcode() == IrOpcode::BufferAtomicIAdd32; });
                if (counter == terms.end() || std::count_if(terms.begin(), terms.end(), [](const IrValue* term) { return term->Opcode() == IrOpcode::BufferAtomicIAdd32; }) != 1) {
                    written.insert(memory.resource);
                    continue;
                }
                const IrValue* atomic = *counter;
                terms.erase(counter);
                std::ranges::sort(terms);
                auto& candidate = records[memory.resource];
                if (candidate.counter == nullptr) {
                    candidate.counter = atomic;
                    candidate.terms = terms;
                }
                if (candidate.counter != atomic || candidate.terms != terms || constant < std::numeric_limits<std::int32_t>::min() || constant > std::numeric_limits<std::int32_t>::max()) candidate.valid = false;
                const auto start = offset->ImmediateU32() + soffset->ImmediateU32() + memory.offset;
                if (memory.formatted) {
                    const auto bytes = memory.typed ? GetFormatInfo(DecodeTBufferFormat(memory.dataFormat, memory.numberFormat)).byteSize : 0u;
                    if (memory.typed && bytes == 0u) candidate.valid = false;
                    candidate.stores.push_back({static_cast<std::int32_t>(constant), start, bytes});
                    continue;
                }
                const auto bytes = memory.dataBits == 8u ? 1u : memory.dataBits == 16u ? 2u : 4u;
                for (std::uint32_t component = 0; component < components; ++component) candidate.stores.push_back({static_cast<std::int32_t>(constant), start + component * 4u, bytes});
            }
        }
        std::vector<MslAppendOutput> appends;
        for (const auto& [resource, candidate] : records) {
            if (!candidate.valid || written.contains(resource)) continue;
            const auto& counter = Memory(*candidate.counter);
            if (counter.kind != ResourceKind::Buffer || counter.gpuDescriptor || counter.resource == resource) continue;
            appends.push_back({BufferElement(counter.resource), BufferElement(resource), candidate.stores});
        }
        return appends;
    }

    ShaderModuleFacts Facts() const {
        ShaderModuleFacts facts;
        facts.storesThroughAddresses = program.Info().bdaWrites;
        facts.faultReportOnly = faultBuffer && !program.Info().bdaWrites && !writesSrtGuard;
        facts.declaresStorePages = !vertexStage && !pixelStage && dispatchSpecs.contains(PipelineSpecialization::StorePages);
        facts.declaresAtomicLockTable = dispatchSpecs.contains(PipelineSpecialization::AtomicLockTableBase);
        facts.writesLayerOrViewport = writesLayer || writesViewport;
        facts.exportsPosition = exportsPosition;
        facts.tessellationControlStride = program.Metadata().tessellationControlStride;
        facts.tessellationControlStrideLimit = program.Metadata().tessellationControlStrideLimit;
        if (vertexStage) {
            std::set<std::uint32_t> locations;
            for (const auto& [index, location] : parameterOutputs) locations.insert(location);
            facts.outputs.assign(locations.begin(), locations.end());
            for (const auto& [location, attribute] : vertexAttributes) facts.inputs.push_back(location);
        }
        if (pixelStage) {
            facts.earlyFragmentTests = DeclaresEarlyTests();
            facts.fragmentInterlock = !mergeTextures.empty();
            facts.perSampleShading = std::ranges::any_of(program.Info().inputs, [](const StageInput& input) { return input.kind == StageInputKind::SampleId; });
            facts.readsFrontFacing = usesFrontFacing;
            facts.readsProvokingVertex = usesLayerInput || std::ranges::any_of(pixelInputs, [](const auto& input) { return input.second == "flat"; });
            for (const auto& [slot, qualifier] : pixelInputs) facts.inputs.push_back(slot);
            for (const auto& [index, location] : colorOutputs) {
                facts.outputs.push_back(location);
                if (TargetOutputMode(index) == 7u) facts.uintOutputs.push_back(location);
            }
            std::ranges::sort(facts.outputs);
            std::ranges::sort(facts.uintOutputs);
        }
        return facts;
    }

    bool StoresMemory() const {
        return faultBuffer || WritesResources();
    }

    bool WritesResources(bool countsMerges = true) const {
        const auto& info = program.Info();
        const auto stored = [](const auto& resource) { return resource.written || resource.atomic; };
        if (info.bdaWrites || std::ranges::any_of(info.buffers, stored) || std::ranges::any_of(info.images, [&](const auto& image) { return (countsMerges || !image.targetMerge) && stored(image); })) return true;
        return std::ranges::any_of(program.BlockOrder(), [&](const auto* block) {
            return std::ranges::any_of(block->Instructions(), [&](const auto* instruction) { return WritesGuestMemory(instruction->Opcode()); });
        });
    }

    bool WritesGuestMemory(IrOpcode opcode) const {
        if (IsMslImageAtomic32(opcode) || IsMslAtomic64(opcode) || IsMslWordAtomic(opcode) || IsMslDataCounter(opcode)) return true;
        if (target.coherentBufferAtomics && (opcode == IrOpcode::GuestAcquire || opcode == IrOpcode::GuestRelease)) return true;
        switch (opcode) {
        case IrOpcode::BufferAtomicCmpSwap32:
        case IrOpcode::BufferAtomicSwap32:
        case IrOpcode::BufferAtomicIAdd32:
        case IrOpcode::BufferAtomicISub32:
        case IrOpcode::BufferAtomicSMin32:
        case IrOpcode::BufferAtomicUMin32:
        case IrOpcode::BufferAtomicSMax32:
        case IrOpcode::BufferAtomicUMax32:
        case IrOpcode::BufferAtomicAnd32:
        case IrOpcode::BufferAtomicOr32:
        case IrOpcode::BufferAtomicXor32:
        case IrOpcode::BufferAtomicFMin32:
        case IrOpcode::BufferAtomicFMax32:
        case IrOpcode::SharedAtomicFMin32:
        case IrOpcode::SharedAtomicSwap32:
        case IrOpcode::SharedAtomicInc32:
        case IrOpcode::SharedAtomicDec32:
        case IrOpcode::SharedAtomicRsub32:
        case IrOpcode::SharedAtomicFAdd32:
        case IrOpcode::SharedAtomicCmpst32:
        case IrOpcode::SharedAtomicCmpstF32:
        case IrOpcode::SharedAtomicMskor32:
        case IrOpcode::SharedAtomicWrap32:
        case IrOpcode::SharedAtomicFMax32:
        case IrOpcode::StoreBufferU8:
        case IrOpcode::StoreBufferU16:
        case IrOpcode::StoreBufferU32:
        case IrOpcode::StoreBufferU32x2:
        case IrOpcode::StoreBufferU32x3:
        case IrOpcode::StoreBufferU32x4:
        case IrOpcode::StoreAddressU8:
        case IrOpcode::StoreAddressU16:
        case IrOpcode::StoreAddressU32:
        case IrOpcode::StoreAddressU32x2:
        case IrOpcode::StoreAddressU32x3:
        case IrOpcode::StoreAddressU32x4:
        case IrOpcode::AddressAtomicSwap32:
        case IrOpcode::AddressAtomicCmpSwap32:
        case IrOpcode::AddressAtomicIAdd32:
        case IrOpcode::AddressAtomicISub32:
        case IrOpcode::AddressAtomicSMin32:
        case IrOpcode::AddressAtomicUMin32:
        case IrOpcode::AddressAtomicSMax32:
        case IrOpcode::AddressAtomicUMax32:
        case IrOpcode::AddressAtomicAnd32:
        case IrOpcode::AddressAtomicOr32:
        case IrOpcode::AddressAtomicXor32:
        case IrOpcode::AddressAtomicInc32:
        case IrOpcode::AddressAtomicDec32:
        case IrOpcode::ImageWrite:
        case IrOpcode::SharedAtomicIAdd32:
        case IrOpcode::SharedAtomicISub32:
        case IrOpcode::SharedAtomicSMin32:
        case IrOpcode::SharedAtomicUMin32:
        case IrOpcode::SharedAtomicSMax32:
        case IrOpcode::SharedAtomicUMax32:
        case IrOpcode::SharedAtomicAnd32:
        case IrOpcode::SharedAtomicOr32:
        case IrOpcode::SharedAtomicXor32:
        case IrOpcode::WriteSharedU8:
        case IrOpcode::WriteSharedU16:
        case IrOpcode::WriteSharedU32:
        case IrOpcode::WriteSharedU32x2:
        case IrOpcode::WriteSharedU32x3:
        case IrOpcode::WriteSharedU32x4: return true;
        default: return false;
        }
    }

    std::string PixelWrites() const {
        std::string writes = "!aps5_helper";
        if (inputInfo.pixel->QuadMasked()) writes += " && !aps5_uncovered";
        if (masksWrites) writes += " && !" + Faulted(0u);
        return writes;
    }

    void EmitPixelWrite(const IrValue& instruction) {
        writesFromPixels = true;
        if (IsMslDataCounter(instruction.Opcode())) {
            EmitInstruction(instruction);
            return;
        }
        if (instruction.Type() != IrType::Void) Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + PixelWrites() + ") {");
        ++indent;
        EmitInstruction(instruction);
        --indent;
        Line("}");
    }

    void EmitGuarded(const IrValue& instruction) {
        if (pixelStage && WritesGuestMemory(instruction.Opcode()) && instruction.Opcode() != IrOpcode::GuestAcquire && instruction.Opcode() != IrOpcode::GuestRelease) {
            EmitPixelWrite(instruction);
            return;
        }
        if (!masksWrites || !WritesGuestMemory(instruction.Opcode()) || IsMslDataCounter(instruction.Opcode())) {
            EmitInstruction(instruction);
            return;
        }
        if (halves == 2u && LaneOrderedShared(instruction) && WritesGuestMemory(instruction.Opcode())) {
            if (half != 0u) {
                Line("if (" + Faulted(half) + ") " + Name(instruction) + " = 0u;");
                return;
            }
            for (std::uint32_t which = 0; which < halves; ++which) {
                const auto result = HalfName(instruction, which);
                if (declared.insert(result).second) declarations.push_back("uint " + result + ";");
                Line(result + " = 0u;");
            }
        } else if (instruction.Type() != IrType::Void) {
            Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        }
        Line("if (!" + Faulted(half) + ") {");
        ++indent;
        EmitInstruction(instruction);
        --indent;
        Line("}");
    }

    void ReadConst(const IrValue& instruction) {
        const auto srt = "APS5_BUFFER_0_" + UseBinding(RuntimeAbi::Binding::FlattenedSrt, 0u) + "(0)";
        const auto& resources = program.Resources();
        const auto& guarded = resources.guardedSrtSlots;
        if (!guarded.empty()) {
            const IrValue* slot = instruction.Argument(1)->Resolve();
            if (!slot->HasImmediate()) throw std::runtime_error("MSL emitter: a flattened SRT read at a runtime slot while some slots are guarded");
            const auto found = std::lower_bound(guarded.begin(), guarded.end(), slot->ImmediateU32());
            if (found != guarded.end() && *found == slot->ImmediateU32()) {
                if (!faultBuffer || !faults) throw std::runtime_error("MSL emitter: a guarded SRT slot without a fault buffer");
                writesSrtGuard = true;
                const auto records = resources.srtGuardOffset + static_cast<std::uint32_t>(guarded.size());
                if (records + 3u * guarded.size() >= (1u << BdaAbi::SrtGuardStageShift)) throw std::runtime_error("MSL emitter: more guarded SRT records than the guard word can name");
                const auto name = Name(instruction);
                const auto guard = static_cast<std::uint32_t>(found - guarded.begin());
                Line("const uint " + name + "_g = " + srt + "[" + Hex(resources.srtGuardOffset + guard) + "];");
                Line("if (" + name + "_g != 0u) {");
                const auto value = "((" + Hex(records) + " + (" + name + "_g - 1u) * 3u) | " + Hex(static_cast<std::uint32_t>(resources.stage) << BdaAbi::SrtGuardStageShift) + ")";
                const auto word = "aps5_word(aps5_fault, " + Hex(BdaAbi::SrtGuardWord) + ")";
                if (!masksWrites && !inContinue) Line("    atomic_store_explicit(" + word + ", " + value + ", memory_order_relaxed);");
                else Line("    aps5_cas(" + word + ", 0u, " + value + ");");
                Line("    aps5_stop = true;");
                Line("}");
                StopCheckpoint();
                Define(instruction, srt + "[" + Arg(instruction, 1) + "]");
                FoldStop(instruction);
                return;
            }
        }
        Define(instruction, srt + "[" + Arg(instruction, 1) + "]");
    }

    void UseScratch() {
        if (program.Metadata().splitState) throw MslNotYet("scratch in a part of a split shader, the other parts would not see it");
        constexpr std::uint64_t ScratchBytesPerInvocation = 65536u;
        const auto bytes = static_cast<std::uint64_t>(halves) * program.Info().scratchDwords * 4u;
        if (bytes > ScratchBytesPerInvocation) throw MslNotYet("scratch of " + std::to_string(bytes) + " bytes per invocation, the limit is " + std::to_string(ScratchBytesPerInvocation));
        scratch = true;
    }

    std::string ScratchArray() const {
        return "aps5_scratch_h" + Decimal(half);
    }

    const MemoryInfo& AddressMemory(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        if (memory.kind == ResourceKind::Scratch) {
            if (program.Info().scratchDwords == 0u) throw std::runtime_error("MSL emitter: a scratch access in a program without scratch");
            UseScratch();
            return memory;
        }
        if (!dma) throw std::runtime_error("MSL emitter: an address access in a program without BDA access");
        if (memory.kind == ResourceKind::Flat) {
            if (program.Info().scratchDwords != 0u) UseScratch();
            if (!vertexStage && !pixelStage) {
                const auto* compute = WorkgroupInfo();
                if (compute == nullptr) throw std::runtime_error("MSL emitter: compute input info is missing");
                if (compute->ldsSizeDwords != 0u) SetLdsSize(compute->ldsSizeDwords);
            }
            flatLds = true;
            return memory;
        }
        if (memory.kind != ResourceKind::Global && memory.kind != ResourceKind::ScalarAddress) throw std::runtime_error("MSL emitter: an address access to an unknown resource kind");
        return memory;
    }

    void BvhIntersectRay(const IrValue& instruction) {
        if (BdaByteReads()) throw MslNotYet("BVH ray test with byte-wise BDA reads");
        if (!dma) throw std::runtime_error("MSL emitter: a BVH ray test in a program without BDA access");
        const auto& memory = Memory(instruction);
        const IrValue& address = *instruction.Argument(1)->Resolve();
        const bool a16 = (memory.imageSampleFlags & RdnaImageSampleFlagA16) != 0u;
        const bool node64 = memory.addressIsFull;
        const std::uint32_t ray = node64 ? 2u : 1u;
        const auto name = Name(instruction);
        const auto p = name + "_";
        const auto pc = Pc(instruction);
        std::uint32_t counter = 0;
        const auto value = [&](const char* type, const std::string& expression) {
            const auto id = p + "t" + Decimal(counter++);
            Line("const " + std::string(type) + " " + id + " = " + expression + ";");
            return id;
        };
        const auto f = [&](const std::string& expression) { return value("float", expression); };
        const auto u = [&](const std::string& expression) { return value("uint", expression); };
        const auto b = [&](const std::string& expression) { return value("bool", expression); };
        const auto component = [&](std::uint32_t index) { return Arg(address, index); };
        const auto word = [&](std::uint32_t index) { return Arg(instruction, 0) + "[" + Decimal(index) + "]"; };
        const auto half = [&](const std::string& raw) { return "as_type<float>(" + HalfBitsToFloatBits(raw) + ")"; };
        const auto pick = [&](const std::string& condition, const std::string& whenTrue, const std::string& whenFalse) { return "(" + condition + " ? " + whenTrue + " : " + whenFalse + ")"; };
        Line(Declare(instruction) + " = uint4(0xffffffffu);");
        Line("if (" + Arg(instruction, 2) + ") {");
        ++indent;
        const auto nodeLow = u(component(0));
        const auto node = value("ulong", node64 ? "ulong(" + nodeLow + ") | (ulong(" + component(1) + ") << 32u)" : "ulong(" + nodeLow + ")");
        const auto type = u(nodeLow + " & 7u");
        const auto nodeIndex = value("ulong", node + " >> 3u");
        const auto baseUnits = value("ulong", "ulong(" + word(0) + ") | (ulong(" + word(1) + " & 0xffu) << 32u)");
        const auto lastNode = value("ulong", "ulong(" + word(2) + ") | (ulong(" + word(3) + " & 0x3ffu) << 32u)");
        const auto boxGrow = u("(" + word(1) + " >> 23u) & 0xffu");
        const auto boxSort = b("(" + word(1) + " & 0x80000000u) != 0u");
        const auto barycentrics = b("(" + word(3) + " & 0x1000000u) != 0u");
        const auto nodeAddress = value("ulong", "(" + baseUnits + " << 8u) + ((" + node + " & ~7ul) << 3u)");
        const auto within = [&](const char* compare) {
            const auto inRange = nodeIndex + " " + compare + " " + lastNode;
            return node64 ? "(" + inRange + ")" : "(" + baseUnits + " != 0ul && " + inRange + ")";
        };
        const auto valid = b(within("<="));
        const auto isTriangle = b(valid + " && " + type + " <= 3u");
        const auto isBox16 = b(valid + " && " + type + " == 4u");
        const auto isBox32 = b(within("<") + " && " + type + " == 5u");
        const auto extent = f("as_type<float>(" + component(ray) + ")");
        std::array<std::string, 3> origin;
        std::array<std::string, 3> direction;
        std::array<std::string, 3> inverse;
        for (std::uint32_t axis = 0; axis < 3u; ++axis) {
            origin[axis] = f("as_type<float>(" + component(ray + 1u + axis) + ")");
            if (!a16) {
                direction[axis] = f("as_type<float>(" + component(ray + 4u + axis) + ")");
                inverse[axis] = f("as_type<float>(" + component(ray + 7u + axis) + ")");
                continue;
            }
            const auto packedHalf = [&](std::uint32_t index) {
                const auto packed = component(ray + 4u + index / 2u);
                return f(half(index % 2u == 0u ? "(" + packed + " & 0xffffu)" : "(" + packed + " >> 16u)"));
            };
            direction[axis] = packedHalf(axis);
            inverse[axis] = packedHalf(3u + axis);
        }
        const auto nodeDwords = [&](std::uint32_t count) {
            const auto d = p + "d" + Decimal(counter++);
            const auto bytes = Decimal(count * 4u) + "u";
            Line("uint " + d + "[" + Decimal(count) + "] = {};");
            const auto physical = value("ulong", "aps5_bda_lookup(aps5_b, " + nodeAddress + ", " + bytes + ", " + pc + ", " + Hex(BdaAbi::Read) + ", false)");
            const auto mapped = b(physical + " != 0ul && (" + physical + " & 3ul) == 0ul");
            Line("if (!" + mapped + ") aps5_bda_fault(aps5_b, " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::Unmapped)) + "u, " + nodeAddress + ", " + bytes + ", " + pc + ");");
            Line("if (" + mapped + ") for (uint i = 0u; i < " + Decimal(count) + "u; ++i) " + d + "[i] = *reinterpret_cast<device uint*>(" + physical + " + ulong(i * 4u));");
            return d;
        };
        using Vector = std::array<std::string, 3>;
        const auto sub = [&](const Vector& l, const Vector& r) { return Vector{f(l[0] + " - " + r[0]), f(l[1] + " - " + r[1]), f(l[2] + " - " + r[2])}; };
        const auto cross = [&](const Vector& l, const Vector& r) {
            const auto term = [&](std::uint32_t i, std::uint32_t j) { return f("(" + l[i] + " * " + r[j] + ") - (" + l[j] + " * " + r[i] + ")"); };
            return Vector{term(1, 2), term(2, 0), term(0, 1)};
        };
        const auto dot = [&](const Vector& l, const Vector& r) { return f("((" + l[0] + " * " + r[0] + ") + (" + l[1] + " * " + r[1] + ")) + (" + l[2] + " * " + r[2] + ")"); };
        const auto store = [&](const std::array<std::string, 4>& values) { Line(name + " = uint4(" + values[0] + ", " + values[1] + ", " + values[2] + ", " + values[3] + ");"); };
        Line("if (" + isTriangle + ") {");
        ++indent;
        {
            const auto d = nodeDwords(16u);
            const auto isType = [&](std::uint32_t kind) { return "(" + type + " == " + Decimal(kind) + "u)"; };
            const auto vertex = [&](std::array<std::uint32_t, 4> byType, std::uint32_t axis) {
                const auto at = [&](std::uint32_t index) { return "as_type<float>(" + d + "[" + Decimal(index * 3u + axis) + "])"; };
                return f(pick(isType(3u), at(byType[3]), pick(isType(2u), at(byType[2]), pick(isType(1u), at(byType[1]), at(byType[0])))));
            };
            Vector v1;
            Vector v2;
            Vector v3;
            for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                v1[axis] = vertex({0u, 1u, 2u, 2u}, axis);
                v2[axis] = vertex({1u, 3u, 3u, 4u}, axis);
                v3[axis] = vertex({2u, 2u, 4u, 0u}, axis);
            }
            const auto e1 = sub(v2, v1);
            const auto e2 = sub(v3, v1);
            const auto e3 = sub(origin, v1);
            const auto s1 = cross(direction, e2);
            const auto s2 = cross(e3, e1);
            const auto tNum = dot(e2, s2);
            const auto tDenom = dot(s1, e1);
            const auto iNum = dot(e3, s1);
            const auto jNum = dot(direction, s2);
            const auto t = f(tNum + " / " + tDenom);
            const auto uu = f(iNum + " / " + tDenom);
            const auto vv = f(jNum + " / " + tDenom);
            const auto missed = b("(((" + uu + " < 0.0f) || (" + uu + " > 1.0f)) || ((" + vv + " < 0.0f) || ((" + uu + " + " + vv + ") > 1.0f))) || (" + t + " < 0.0f)");
            const auto signedInfinity = f("as_type<float>((as_type<uint>(" + tDenom + ") & 0x80000000u) | 0x7f800000u)");
            const auto baryNum = f(pick(missed, signedInfinity, tNum));
            const auto tNumOut = f(pick(missed, "as_type<float>(0x7f800000u)", tNum));
            const auto tDenomOut = f(pick(missed, "1.0f", tDenom));
            const auto triangleId = d + "[15]";
            const auto shift = u(type + " << 3u");
            const auto rest = f("(" + tDenom + " - " + iNum + ") - " + jNum);
            const auto barycentric = [&](std::uint32_t sourceShift) {
                const auto source = u("(" + triangleId + " >> (" + shift + " + " + Decimal(sourceShift) + "u)) & 3u");
                return f(pick(source + " == 1u", iNum, pick(source + " == 2u", jNum, rest)));
            };
            const auto first = barycentric(0u);
            const auto second = barycentric(2u);
            store({pick(barycentrics, "as_type<uint>(" + baryNum + ")", "as_type<uint>(" + tNumOut + ")"), pick(barycentrics, "as_type<uint>(" + tDenom + ")", "as_type<uint>(" + tDenomOut + ")"), pick(barycentrics, "as_type<uint>(" + first + ")", "(" + triangleId + " + " + type + ")"), pick(barycentrics, "as_type<uint>(" + second + ")", pick("!" + missed, "1u", "0u"))});
        }
        --indent;
        const auto boxes = [&](bool fp16) {
            const auto d = nodeDwords(fp16 ? 16u : 28u);
            const auto bound = [&](std::uint32_t child, std::uint32_t index) {
                const auto position = child * 6u + index;
                if (!fp16) return "as_type<float>(" + d + "[" + Decimal(4u + position) + "])";
                const auto packed = d + "[" + Decimal(4u + position / 2u) + "]";
                return half(position % 2u == 0u ? "(" + packed + " & 0xffffu)" : "(" + packed + " >> 16u)");
            };
            const auto nanMax = [&](const std::string& l, const std::string& r) { return f(pick("isnan(" + r + ") || " + l + " > " + r, l, r)); };
            const auto nanMin = [&](const std::string& l, const std::string& r) { return f(pick("isnan(" + r + ") || " + l + " < " + r, l, r)); };
            const auto growFactor = f("1.0f + (float(" + boxGrow + ") * as_type<float>(0x33800000u))");
            std::string rayNan = b("isnan(" + origin[0] + ") || isnan(" + inverse[0] + ")");
            for (std::uint32_t axis = 1; axis < 3u; ++axis) rayNan = b(rayNan + " || (isnan(" + origin[axis] + ") || isnan(" + inverse[axis] + "))");
            std::array<std::string, 4> children;
            std::array<std::string, 4> keys;
            for (std::uint32_t child = 0; child < 4u; ++child) {
                std::string enter;
                std::string leave;
                for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                    const auto planeMin = f("(" + bound(child, axis) + " - " + origin[axis] + ") * " + inverse[axis]);
                    const auto planeMax = f("(" + bound(child, axis + 3u) + " - " + origin[axis] + ") * " + inverse[axis]);
                    const auto positive = b(inverse[axis] + " >= 0.0f");
                    const auto nearPlane = f(pick(positive, planeMin, planeMax));
                    const auto farPlane = f(pick(positive, planeMax, planeMin));
                    enter = axis == 0u ? nearPlane : nanMax(enter, nearPlane);
                    leave = axis == 0u ? farPlane : nanMin(leave, farPlane);
                }
                const auto nan = b(rayNan + " || (isnan(" + enter + ") || isnan(" + leave + "))");
                const auto minT = f(pick(nan, "as_type<float>(0x7f800000u)", pick(enter + " > 0.0f", enter, "0.0f")));
                const auto maxT = f(pick(nan, "as_type<float>(0xff800000u)", pick(leave + " < " + extent, leave, extent)));
                const auto hit = b(minT + " <= (" + maxT + " * " + growFactor + ")");
                children[child] = u(pick(hit, d + "[" + Decimal(child) + "]", "0xffffffffu"));
                keys[child] = minT;
            }
            auto sorted = children;
            for (const auto& [l, r] : std::array<std::pair<std::uint32_t, std::uint32_t>, 5>{{{0, 2}, {1, 3}, {0, 1}, {2, 3}, {1, 2}}}) {
                const auto swap = b("(" + sorted[r] + " != 0xffffffffu && " + keys[r] + " < " + keys[l] + ") || " + sorted[l] + " == 0xffffffffu");
                const auto sortedL = u(pick(swap, sorted[r], sorted[l]));
                const auto sortedR = u(pick(swap, sorted[l], sorted[r]));
                const auto keyL = f(pick(swap, keys[r], keys[l]));
                const auto keyR = f(pick(swap, keys[l], keys[r]));
                sorted[l] = sortedL;
                sorted[r] = sortedR;
                keys[l] = keyL;
                keys[r] = keyR;
            }
            store({pick(boxSort, sorted[0], children[0]), pick(boxSort, sorted[1], children[1]), pick(boxSort, sorted[2], children[2]), pick(boxSort, sorted[3], children[3])});
        };
        Line("} else if (" + isBox16 + ") {");
        ++indent;
        boxes(true);
        --indent;
        Line("} else if (" + isBox32 + ") {");
        ++indent;
        boxes(false);
        --indent;
        Line("}");
        --indent;
        Line("}");
    }

    std::string Pc(const IrValue& instruction) const {
        return Hex(instruction.Flags<MemoryFlags>().pc);
    }

    std::string Coherent(const MemoryInfo& memory) const {
        return memory.coherent ? "true" : "false";
    }

    std::string AddressWords(const std::string& low, const std::string& high) const {
        return "(ulong(" + low + ") | (ulong(" + high + ") << 32u))";
    }

    std::string GuestAddressBase(const IrValue& instruction, const MemoryInfo& memory) {
        auto low = Arg(instruction, 1);
        if (memory.kind == ResourceKind::ScalarAddress) low = "(" + low + " & 0xfffffffcu)";
        if (memory.addressIsFull) return AddressWords(low, Arg(instruction, 2));
        const IrValue* handle = instruction.Argument(0)->Resolve();
        if (handle->Opcode() != IrOpcode::GetAddressResource || handle->ArgumentCount() != 2u) throw std::runtime_error("MSL emitter: an address access without an address base pair");
        return "aps5_bda_move(aps5_b, " + AddressWords(Arg(*handle, 0), Arg(*handle, 1)) + ", ulong(" + low + "), false, " + Pc(instruction) + ", aps5_stop)";
    }

    std::string AddImmediate(const IrValue& instruction, const std::string& address, std::int32_t immediate) const {
        if (immediate == 0) return address;
        const auto magnitude = immediate < 0 ? static_cast<std::uint64_t>(-static_cast<std::int64_t>(immediate)) : static_cast<std::uint64_t>(immediate);
        return "aps5_bda_move(aps5_b, " + address + ", " + Decimal(static_cast<std::uint32_t>(magnitude)) + "ul, " + (immediate < 0 ? "true" : "false") + ", " + Pc(instruction) + ", aps5_stop)";
    }

    std::string GuestAddress(const IrValue& instruction, const MemoryInfo& memory) {
        const auto base = GuestAddressBase(instruction, memory);
        auto immediate = static_cast<std::int32_t>(memory.offset);
        if (memory.kind == ResourceKind::ScalarAddress) immediate = static_cast<std::int32_t>(memory.offset & ~3u);
        return AddImmediate(instruction, base, immediate);
    }

    static std::uint32_t UsedDwords(const IrValue& instruction, std::uint32_t dwords) {
        const auto all = (1u << dwords) - 1u;
        if (dwords == 1u) return all;
        std::uint32_t used = 0;
        for (const IrValue* user : instruction.Uses()) {
            const auto opcode = user->Opcode();
            if (opcode != IrOpcode::CompositeExtractU32x2 && opcode != IrOpcode::CompositeExtractU32x3 && opcode != IrOpcode::CompositeExtractU32x4) return all;
            const IrValue* index = user->ArgumentCount() > 1u ? user->Argument(1) : nullptr;
            if (index == nullptr || !index->HasImmediate() || index->ImmediateU32() >= dwords) return all;
            used |= 1u << index->ImmediateU32();
        }
        return used;
    }

    std::string FlatHigh(const std::string& address) const {
        return "uint(" + address + " >> 32u)";
    }

    void FlatLoad(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t bits, std::uint32_t dwords) {
        const auto name = Name(instruction);
        const auto probe = BdaByteReads() ? std::string("false") : std::string("true");
        Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        if (dwords > 1u) {
            Line("const ulong " + name + "_b = " + GuestAddressBase(instruction, memory) + ";");
            Line("const ulong " + name + "_a = " + AddImmediate(instruction, name + "_b", static_cast<std::int32_t>(memory.offset)) + ";");
        } else {
            Line("const ulong " + name + "_a = " + GuestAddress(instruction, memory) + ";");
        }
        Line("if (!aps5_stop) {");
        ++indent;
        Line("const uint " + name + "_h = " + FlatHigh(name + "_a") + ";");
        Line("if (" + name + "_h == " + Hex(SharedApertureHigh) + ") {");
        if (ldsDwords != 0u) {
            const auto load = [&](std::uint32_t component) {
                const auto low = component == 0u ? "uint(" + name + "_a)" : "(uint(" + name + "_a) + " + Hex(component * 4u) + ")";
                return "aps5_flat_lds_load(aps5_lds, " + Hex(ldsDwords) + ", " + low + ", " + Decimal(dwords > 1u ? 4u : bits / 8u) + "u)";
            };
            if (dwords == 1u) {
                Line("    " + name + " = " + load(0u) + ";");
            } else {
                std::string joined;
                for (std::uint32_t component = 0; component < dwords; ++component) joined += (component == 0u ? "" : ", ") + load(component);
                Line("    " + name + " = uint" + Decimal(dwords) + "(" + joined + ");");
            }
        }
        if (scratch) {
            Line("} else if (" + name + "_h == " + Hex(PrivateApertureHigh) + ") {");
            const auto load = [&](std::uint32_t component) {
                const auto low = component == 0u ? "uint(" + name + "_a)" : "(uint(" + name + "_a) + " + Hex(component * 4u) + ")";
                return "aps5_private_load(" + ScratchArray() + ", " + Hex(program.Info().scratchDwords) + ", " + low + ", " + Decimal(dwords > 1u ? 4u : bits / 8u) + "u)";
            };
            if (dwords == 1u) {
                Line("    " + name + " = " + load(0u) + ";");
            } else {
                std::string joined;
                for (std::uint32_t component = 0; component < dwords; ++component) joined += (component == 0u ? "" : ", ") + load(component);
                Line("    " + name + " = uint" + Decimal(dwords) + "(" + joined + ");");
            }
            Line("} else {");
        } else {
            Line("} else if (" + name + "_h != " + Hex(PrivateApertureHigh) + ") {");
        }
        ++indent;
        if (bits != 32u) {
            const auto bytes = Decimal(bits / 8u) + "u";
            Line("aps5_bda_overflow(aps5_b, " + name + "_a, " + bytes + ", " + Pc(instruction) + ", aps5_stop);");
            Line("if (!aps5_stop) " + name + " = aps5_bda_bytes(aps5_b, " + name + "_a, " + bytes + ", " + Pc(instruction) + ", " + Coherent(memory) + ", aps5_stop);");
        } else if (dwords == 1u) {
            Line(name + " = aps5_bda_read(aps5_b, " + name + "_a, 0u, 1u, " + Pc(instruction) + ", " + Coherent(memory) + ", " + probe + ", aps5_stop).x;");
        } else {
            Line("const uint4 " + name + "_v = aps5_bda_read(aps5_b, " + name + "_b, " + Hex(memory.offset) + ", " + Hex((1u << dwords) - 1u) + ", " + Pc(instruction) + ", " + Coherent(memory) + ", " + probe + ", aps5_stop);");
            Line(name + " = " + (dwords == 2u ? name + "_v.xy" : dwords == 3u ? name + "_v.xyz" : name + "_v") + ";");
        }
        --indent;
        Line("}");
        --indent;
        Line("}");
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    void FlatStore(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t bits, std::uint32_t dwords) {
        if (!program.Info().bdaWrites) throw MslNotYet("flat store in a program without BDA writes");
        const auto prefix = "s" + Name(instruction) + "_";
        const auto data = Arg(instruction, instruction.ArgumentCount() - 2u);
        const auto pc = Pc(instruction);
        const auto value = [&](std::uint32_t dword) { return dwords == 1u ? data : data + "." + "xyzw"[dword]; };
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        if (dwords > 1u) {
            Line("const ulong " + prefix + "b = " + GuestAddressBase(instruction, memory) + ";");
            Line("const ulong " + prefix + "f = " + AddImmediate(instruction, prefix + "b", static_cast<std::int32_t>(memory.offset)) + ";");
        } else {
            Line("const ulong " + prefix + "f = " + GuestAddress(instruction, memory) + ";");
        }
        StopCheckpoint();
        Line("if (!aps5_stop) {");
        ++indent;
        Line("const uint " + prefix + "h = " + FlatHigh(prefix + "f") + ";");
        Line("if (" + prefix + "h == " + Hex(SharedApertureHigh) + ") {");
        if (ldsDwords != 0u) {
            for (std::uint32_t dword = 0; dword < dwords; ++dword) {
                const auto low = dword == 0u ? "uint(" + prefix + "f)" : "(uint(" + prefix + "f) + " + Hex(dword * 4u) + ")";
                Line("    aps5_flat_lds_store(aps5_lds, " + Hex(ldsDwords) + ", " + low + ", " + value(dword) + ", " + Decimal(dwords > 1u ? 4u : bits / 8u) + "u);");
            }
        }
        if (scratch) {
            Line("} else if (" + prefix + "h == " + Hex(PrivateApertureHigh) + ") {");
            for (std::uint32_t dword = 0; dword < dwords; ++dword) {
                const auto low = dword == 0u ? "uint(" + prefix + "f)" : "(uint(" + prefix + "f) + " + Hex(dword * 4u) + ")";
                Line("    aps5_private_store(" + ScratchArray() + ", " + Hex(program.Info().scratchDwords) + ", " + low + ", " + value(dword) + ", " + Decimal(dwords > 1u ? 4u : bits / 8u) + "u);");
            }
            Line("} else {");
        } else {
            Line("} else if (" + prefix + "h != " + Hex(PrivateApertureHigh) + ") {");
        }
        ++indent;
        if (dwords == 1u) {
            Line("aps5_bda_store(aps5_b, " + prefix + "f, " + data + ", " + Decimal(bits / 8u) + "u, " + pc + ", " + Coherent(memory) + ");");
        } else {
            for (std::uint32_t dword = 0; dword < dwords; ++dword) {
                Line("const ulong " + prefix + "a" + Decimal(dword) + " = " + AddImmediate(instruction, prefix + "b", static_cast<std::int32_t>(memory.offset + dword * 4u)) + ";");
                Line("if (!aps5_stop) aps5_bda_store(aps5_b, " + prefix + "a" + Decimal(dword) + ", " + value(dword) + ", 4u, " + pc + ", " + Coherent(memory) + ");");
            }
        }
        --indent;
        Line("}");
        --indent;
        Line("}");
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    std::string ScratchAddress(const IrValue& instruction, const MemoryInfo& memory) {
        const auto offset = static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(memory.offset)));
        return "aps5_scratch_address(" + Arg(instruction, 1) + ", " + Arg(instruction, 2) + ", " + std::to_string(offset) + "ul)";
    }

    void ScratchLoad(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t bits, std::uint32_t dwords) {
        if (dwords != 1u) throw std::runtime_error("MSL emitter: a wide scratch load");
        Line(Declare(instruction) + " = " + Arg(instruction, instruction.ArgumentCount() - 1u) + " ? aps5_scratch_load(" + ScratchArray() + ", " + Hex(program.Info().scratchDwords) + ", " + ScratchAddress(instruction, memory) + ", " + Decimal(bits) + "u) : 0u;");
    }

    void ScratchStore(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t bits, std::uint32_t dwords) {
        if (dwords != 1u) throw std::runtime_error("MSL emitter: a wide scratch store");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") aps5_scratch_store(" + ScratchArray() + ", " + Hex(program.Info().scratchDwords) + ", " + ScratchAddress(instruction, memory) + ", " + Arg(instruction, instruction.ArgumentCount() - 2u) + ", " + Decimal(bits) + "u);");
    }

    void AddressLoad(const IrValue& instruction, std::uint32_t bits, std::uint32_t dwords) {
        if (Memory(instruction).planningOnly && (dwords > 1u || bits == 32u)) return;
        const auto& memory = AddressMemory(instruction);
        if (memory.kind == ResourceKind::Flat) return FlatLoad(instruction, memory, bits, dwords);
        if (memory.kind == ResourceKind::Scratch) return ScratchLoad(instruction, memory, bits, dwords);
        if (dwords > 1u && memory.kind == ResourceKind::ScalarAddress) throw std::runtime_error("MSL emitter: a wide scalar address load");
        const auto name = Name(instruction);
        Line(Declare(instruction) + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        const auto probe = BdaByteReads() ? std::string("false") : std::string("true");
        if (bits != 32u) {
            const auto bytes = Decimal(bits / 8u) + "u";
            Line("const ulong " + name + "_a = " + GuestAddress(instruction, memory) + ";");
            Line("if (!aps5_stop) aps5_bda_overflow(aps5_b, " + name + "_a, " + bytes + ", " + Pc(instruction) + ", aps5_stop);");
            Line("if (!aps5_stop) " + name + " = aps5_bda_bytes(aps5_b, " + name + "_a, " + bytes + ", " + Pc(instruction) + ", " + Coherent(memory) + ", aps5_stop);");
        } else if (dwords == 1u) {
            Line("const ulong " + name + "_a = " + GuestAddress(instruction, memory) + ";");
            Line("if (!aps5_stop) " + name + " = aps5_bda_read(aps5_b, " + name + "_a, 0u, 1u, " + Pc(instruction) + ", " + Coherent(memory) + ", " + probe + ", aps5_stop).x;");
        } else {
            const auto used = UsedDwords(instruction, dwords);
            if (used != 0u) {
                Line("const ulong " + name + "_a = " + GuestAddressBase(instruction, memory) + ";");
                Line("uint4 " + name + "_v = uint4(0u);");
                Line("if (!aps5_stop) " + name + "_v = aps5_bda_read(aps5_b, " + name + "_a, " + Hex(memory.offset) + ", " + Hex(used) + ", " + Pc(instruction) + ", " + Coherent(memory) + ", " + probe + ", aps5_stop);");
                Line(name + " = " + (dwords == 2u ? name + "_v.xy" : dwords == 3u ? name + "_v.xyz" : name + "_v") + ";");
            }
        }
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    void AddressStore(const IrValue& instruction, std::uint32_t bits, std::uint32_t dwords) {
        const auto& memory = AddressMemory(instruction);
        if (memory.kind == ResourceKind::Flat) return FlatStore(instruction, memory, bits, dwords);
        if (memory.kind == ResourceKind::Scratch) return ScratchStore(instruction, memory, bits, dwords);
        if (memory.kind != ResourceKind::Global) throw std::runtime_error("MSL emitter: a store to a scalar address resource");
        if (!program.Info().bdaWrites) throw std::runtime_error("MSL emitter: an address store in a program without BDA writes");
        const auto prefix = "s" + Name(instruction) + "_";
        const auto data = Arg(instruction, instruction.ArgumentCount() - 2u);
        const auto pc = Pc(instruction);
        const auto coherent = Coherent(memory);
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        if (dwords == 1u) {
            Line("const ulong " + prefix + "a = " + GuestAddress(instruction, memory) + ";");
            StopCheckpoint();
            Line("aps5_bda_store(aps5_b, " + prefix + "a, " + data + ", " + Decimal(bits / 8u) + "u, " + pc + ", " + coherent + ");");
        } else {
            Line("const ulong " + prefix + "b = " + GuestAddressBase(instruction, memory) + ";");
            for (std::uint32_t dword = 0; dword < dwords; ++dword) {
                Line("const ulong " + prefix + "a" + Decimal(dword) + " = " + AddImmediate(instruction, prefix + "b", static_cast<std::int32_t>(memory.offset + dword * 4u)) + ";");
            }
            StopCheckpoint();
            const auto value = [&](std::uint32_t dword) { return data + "." + "xyzw"[dword]; };
            const auto separate = [&](const std::string& indentText) {
                for (std::uint32_t dword = 0; dword < dwords; ++dword) {
                    Line(indentText + "*reinterpret_cast<" + (memory.coherent ? std::string("APS5_COHERENT ") : std::string()) + "device uint*>(" + prefix + "p + " + Decimal(dword * 4u) + "ul) = " + value(dword) + ";");
                }
            };
            if (BdaByteReads()) {
                for (std::uint32_t dword = 0; dword < dwords; ++dword) Line("aps5_bda_store(aps5_b, " + prefix + "a" + Decimal(dword) + ", " + value(dword) + ", 4u, " + pc + ", " + coherent + ");");
            } else {
                Line("const ulong " + prefix + "p = aps5_bda_lookup(aps5_b, " + prefix + "a0, " + Decimal(dwords * 4u) + "u, " + pc + ", " + Decimal(BdaAbi::Write) + "u, false);");
                Line("if (" + prefix + "p != 0ul && (" + prefix + "a0 & 3ul) == 0ul && (" + prefix + "p & 3ul) == 0ul) {");
                if (dwords == 3u) {
                    separate("    ");
                } else {
                    const auto vector = dwords == 2u ? std::string("uint2") : std::string("uint4");
                    Line("    if ((" + prefix + "p & " + Decimal(dwords * 4u - 1u) + "ul) == 0ul) {");
                    Line("        *reinterpret_cast<" + (memory.coherent ? std::string("APS5_COHERENT ") : std::string()) + "device " + vector + "*>(" + prefix + "p) = " + data + ";");
                    Line("    } else {");
                    separate("        ");
                    Line("    }");
                }
                const auto last = prefix + "a" + Decimal(dwords - 1u);
                Line("    aps5_bda_note(aps5_b, " + prefix + "a0);");
                Line("    if ((" + prefix + "a0 >> " + Decimal(BdaAbi::WrittenPageShift) + "u) != (" + last + " >> " + Decimal(BdaAbi::WrittenPageShift) + "u)) aps5_bda_note(aps5_b, " + last + ");");
                Line("} else {");
                for (std::uint32_t dword = 0; dword < dwords; ++dword) Line("    aps5_bda_store(aps5_b, " + prefix + "a" + Decimal(dword) + ", " + value(dword) + ", 4u, " + pc + ", " + coherent + ");");
                Line("}");
            }
        }
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    MslWordAtomicOperands AddressWordOperands(const IrValue& instruction, const std::string& target, const std::string& value) {
        wordAtomics = true;
        return {target, value, IsMslWordCompareSwap(instruction.Opcode()) ? Arg(instruction, 4) : std::string(), Memory(instruction).flushDenormals};
    }

    std::string PrivateAtomicNext(const IrValue& instruction, const std::string& old, const std::string& value) {
        if (IsMslWordAtomic(instruction.Opcode())) return MslWordAtomicNext(instruction.Opcode(), AddressWordOperands(instruction, old, value));
        const auto signedPick = [&](const char* function) { return "as_type<uint>(" + std::string(function) + "(as_type<int>(" + old + "), as_type<int>(" + value + ")))"; };
        switch (instruction.Opcode()) {
        case IrOpcode::AddressAtomicSwap32: return value;
        case IrOpcode::AddressAtomicCmpSwap32: return "(" + old + " == " + Arg(instruction, 4) + " ? " + value + " : " + old + ")";
        case IrOpcode::AddressAtomicIAdd32: return old + " + " + value;
        case IrOpcode::AddressAtomicISub32: return old + " - " + value;
        case IrOpcode::AddressAtomicUMin32: return "min(" + old + ", " + value + ")";
        case IrOpcode::AddressAtomicUMax32: return "max(" + old + ", " + value + ")";
        case IrOpcode::AddressAtomicSMin32: return signedPick("min");
        case IrOpcode::AddressAtomicSMax32: return signedPick("max");
        case IrOpcode::AddressAtomicAnd32: return old + " & " + value;
        case IrOpcode::AddressAtomicOr32: return old + " | " + value;
        case IrOpcode::AddressAtomicXor32: return old + " ^ " + value;
        case IrOpcode::AddressAtomicInc32: return "(" + old + " >= " + value + " ? 0u : " + old + " + 1u)";
        case IrOpcode::AddressAtomicDec32: return "((" + old + " == 0u || " + old + " > " + value + ") ? " + value + " : " + old + " - 1u)";
        default: throw MslNotYet("opcode " + std::string(IrOpcodeName(instruction.Opcode())));
        }
    }

    void AddressAtomic(const IrValue& instruction) {
        const auto& memory = AddressMemory(instruction);
        const bool flat = memory.kind == ResourceKind::Flat;
        if (flat && !program.Info().bdaWrites) throw MslNotYet("flat atomic in a program without BDA writes");
        if (memory.kind == ResourceKind::Scratch) throw MslNotYet("scratch atomic");
        if (memory.kind != ResourceKind::Global && !flat) throw std::runtime_error("MSL emitter: an atomic on a scalar address resource");
        if (!program.Info().bdaWrites) throw std::runtime_error("MSL emitter: an address atomic in a program without BDA writes");
        const auto name = Name(instruction);
        const auto value = Arg(instruction, 3);
        const auto atomicOn = [&](const std::string& pointer, const std::string& signedPointer, const std::string& cas) {
            if (IsMslWordAtomic(instruction.Opcode())) return MslWordAtomic(instruction.Opcode(), AddressWordOperands(instruction, pointer, value));
            switch (instruction.Opcode()) {
            case IrOpcode::AddressAtomicSwap32: return "atomic_exchange_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicCmpSwap32: return cas + "(" + pointer + ", " + Arg(instruction, 4) + ", " + value + ")";
            case IrOpcode::AddressAtomicIAdd32: return "atomic_fetch_add_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicISub32: return "atomic_fetch_sub_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicUMin32: return "atomic_fetch_min_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicUMax32: return "atomic_fetch_max_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicSMin32: return "as_type<uint>(atomic_fetch_min_explicit(" + signedPointer + ", as_type<int>(" + value + "), memory_order_relaxed))";
            case IrOpcode::AddressAtomicSMax32: return "as_type<uint>(atomic_fetch_max_explicit(" + signedPointer + ", as_type<int>(" + value + "), memory_order_relaxed))";
            case IrOpcode::AddressAtomicAnd32: return "atomic_fetch_and_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicOr32: return "atomic_fetch_or_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicXor32: return "atomic_fetch_xor_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
            case IrOpcode::AddressAtomicInc32: return "aps5_atomic_inc(" + pointer + ", " + value + ")";
            case IrOpcode::AddressAtomicDec32: return "aps5_atomic_dec(" + pointer + ", " + value + ")";
            default: throw MslNotYet("opcode " + std::string(IrOpcodeName(instruction.Opcode())));
            }
        };
        AddressAtomicFlow(instruction, memory, 4u, name + " = " + atomicOn("aps5_device_word(" + name + "_p)", "reinterpret_cast<device atomic_int*>(" + name + "_p)", "aps5_cas") + ";",
            [&] {
                Line(LdsSpace() + " uint* const " + name + "_t = &aps5_lds[uint(" + name + "_a) >> 2u];");
                const auto statement = name + " = " + atomicOn(LdsAtomic() + "(" + name + "_t)", LdsAtomic("atomic_int") + "(" + name + "_t)", "aps5_lds_cas") + ";";
                if (requirements.ldsLock) LockedLds(name + "_l", statement);
                else Line(statement);
            },
            [&] {
                Line("thread uint& " + name + "_s = " + ScratchArray() + "[uint(" + name + "_a) >> 2u];");
                Line(name + " = " + name + "_s;");
                Line(name + "_s = " + PrivateAtomicNext(instruction, name, value) + ";");
            });
    }

    void AddressAtomic64(const IrValue& instruction) {
        const auto& memory = AddressMemory(instruction);
        RefuseNativeAtomics64(DeviceFeature::Int64Atomics);
        if (memory.kind == ResourceKind::Scratch) throw MslNotYet("scratch atomic");
        if (memory.kind != ResourceKind::Global && memory.kind != ResourceKind::Flat) throw std::runtime_error("MSL emitter: an atomic on a scalar address resource");
        if (!program.Info().bdaWrites) throw std::runtime_error("MSL emitter: an address atomic in a program without BDA writes");
        atomics64 = true;
        const auto opcode = instruction.Opcode();
        const auto name = Name(instruction);
        const MslAtomic64Operands operands{Qword(instruction, 3u), IsMslCompareSwap64(opcode) ? Qword(instruction, 4u) : std::string(), memory.flushDenormals};
        const auto shared = [&](const char* step) { return LdsAtomic() + "(&aps5_lds[(uint(" + name + "_a) >> 2u)" + step + "])"; };
        const auto scratched = [&](const char* step) { return "&" + ScratchArray() + "[(uint(" + name + "_a) >> 2u)" + step + "]"; };
        AddressAtomicFlow(instruction, memory, 8u, name + " = " + MslAtomic64Words(opcode, "aps5_device_word(" + name + "_p)", "aps5_device_word(" + name + "_p + 4ul)", operands) + ";",
            [&] {
                if (!requirements.ldsLock) throw std::runtime_error("MSL emitter: a 64-bit LDS atomic in a program without the workgroup lock");
                LockedLds(name + "_l", name + " = " + MslAtomic64Words(opcode, shared(""), shared(" + 1u"), operands) + ";");
            },
            [&] { Line(name + " = " + MslAtomic64Words(opcode, scratched(""), scratched(" + 1u"), operands) + ";"); });
    }

    template <typename TShared, typename TScratch>
    void AddressAtomicFlow(const IrValue& instruction, const MemoryInfo& memory, std::uint32_t bytes, const std::string& statement, TShared&& shared, TScratch&& scratched) {
        const auto name = Name(instruction);
        const auto pc = Pc(instruction);
        const auto misaligned = "(" + name + "_a & " + Decimal(bytes - 1u) + "ul) != 0ul";
        const auto last = "(uint(" + name + "_a) >> 2u)" + (bytes == 8u ? " + 1u" : "");
        Line(Declare(instruction) + " = " + (bytes == 8u ? "uint2(0u)" : "0u") + ";");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        Line("const ulong " + name + "_a = " + GuestAddress(instruction, memory) + ";");
        StopCheckpoint();
        const auto unaligned = "aps5_bda_fault(aps5_b, " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::Unaligned)) + "u, " + name + "_a, " + Decimal(bytes) + "u, " + pc + ");";
        if (memory.kind == ResourceKind::Flat) {
            Line("const uint " + name + "_h = " + FlatHigh(name + "_a") + ";");
            Line("if (" + name + "_h == " + Hex(SharedApertureHigh) + " || " + name + "_h == " + Hex(PrivateApertureHigh) + ") {");
            ++indent;
            Line("if (" + misaligned + ") {");
            Line("    " + unaligned);
            if (ldsDwords != 0u) {
                Line("} else if (" + name + "_h == " + Hex(SharedApertureHigh) + " && " + last + " < " + Hex(ldsDwords) + ") {");
                ++indent;
                shared();
                --indent;
            }
            if (scratch) {
                Line("} else if (" + name + "_h == " + Hex(PrivateApertureHigh) + " && " + last + " < " + Hex(program.Info().scratchDwords) + ") {");
                ++indent;
                scratched();
                --indent;
            }
            Line("}");
            --indent;
            Line("} else if (" + misaligned + ") {");
        } else {
            Line("if (" + misaligned + ") {");
        }
        Line("    " + unaligned);
        Line("} else {");
        ++indent;
        Line("const ulong " + name + "_p = aps5_bda_lookup(aps5_b, " + name + "_a, " + Decimal(bytes) + "u, " + pc + ", " + Decimal(BdaAbi::Write) + "u, true);");
        Line("if (" + name + "_p != 0ul) {");
        ++indent;
        DeviceAtomicStatement(name + "_", name + "_a", statement);
        Line("aps5_bda_note(aps5_b, " + name + "_a);");
        --indent;
        Line("}");
        --indent;
        Line("}");
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    std::string BufferAtomicOperation(const IrValue& instruction, const MemoryInfo& memory, const std::string& pointer, const std::string& signedPointer, const std::string& words) {
        const auto value = Arg(instruction, instruction.ArgumentCount() - 2u);
        if (IsMslWordAtomic(instruction.Opcode())) {
            wordAtomics = true;
            const bool compare = IsMslWordCompareSwap(instruction.Opcode());
            return MslWordAtomic(instruction.Opcode(), {pointer, compare ? Arg(instruction, instruction.ArgumentCount() - 3u) : value, compare ? value : std::string(), memory.flushDenormals});
        }
        switch (instruction.Opcode()) {
        case IrOpcode::BufferAtomicSwap32: return "atomic_exchange_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicCmpSwap32: return "aps5_cas(" + pointer + ", " + value + ", " + Arg(instruction, instruction.ArgumentCount() - 3u) + ")";
        case IrOpcode::BufferAtomicIAdd32: return "atomic_fetch_add_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicISub32: return "atomic_fetch_sub_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicUMin32: return "atomic_fetch_min_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicUMax32: return "atomic_fetch_max_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicSMin32: return "as_type<uint>(atomic_fetch_min_explicit(" + signedPointer + ", as_type<int>(" + value + "), memory_order_relaxed))";
        case IrOpcode::BufferAtomicSMax32: return "as_type<uint>(atomic_fetch_max_explicit(" + signedPointer + ", as_type<int>(" + value + "), memory_order_relaxed))";
        case IrOpcode::BufferAtomicAnd32: return "atomic_fetch_and_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicOr32: return "atomic_fetch_or_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicXor32: return "atomic_fetch_xor_explicit(" + pointer + ", " + value + ", memory_order_relaxed)";
        case IrOpcode::BufferAtomicFMin32:
        case IrOpcode::BufferAtomicFMax32:
            return "aps5_device_fminmax(" + words + ", " + value + ", " + (instruction.Opcode() == IrOpcode::BufferAtomicFMax32 ? "true" : "false") + ", " + (memory.flushDenormals ? "true" : "false") + ")";
        default: throw MslNotYet("opcode " + std::string(IrOpcodeName(instruction.Opcode())));
        }
    }

    void GpuBufferAtomic(const IrValue& instruction, const MemoryInfo& memory) {
        if (memory.kind != ResourceKind::Buffer) throw MslNotYet("buffer access of resource kind " + Decimal(static_cast<std::uint32_t>(memory.kind)));
        if (GcnGuestShaders()) throw MslNotYet("GCN buffer through a GPU descriptor");
        if (memory.dataBits != 32u) throw MslNotYet("buffer access of " + Decimal(memory.dataBits) + " bits");
        if (!dma || !program.Info().bdaWrites) throw std::runtime_error("MSL emitter: a buffer atomic through a GPU descriptor in a program without BDA writes");
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        if (handle.Opcode() != IrOpcode::GetBufferResource || handle.ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
        const auto name = Name(instruction);
        const auto prefix = "t" + name + "_";
        const auto pc = Pc(instruction);
        const auto operation = BufferAtomicOperation(instruction, memory, "aps5_device_word(" + prefix + "p)", "reinterpret_cast<device atomic_int*>(" + prefix + "p)", "reinterpret_cast<device uint*>(" + prefix + "p)");
        const bool result = instruction.Type() != IrType::Void;
        if (result) Line(Declare(instruction) + " = 0u;");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        GpuDescriptorSetup(instruction, handle, prefix, GpuBufferLane(), pc);
        Line("const uint2 " + prefix + "a = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset) + ", " + Arg(instruction, 3) + ", 4u);");
        Line("ulong " + prefix + "g = 0ul;");
        Line("if (!aps5_stop) " + prefix + "g = aps5_bda_move(aps5_b, " + prefix + "base, ulong(" + prefix + "a.x), false, " + pc + ", aps5_stop) & ~3ul;");
        Line("if (!aps5_stop && " + prefix + "a.y != 0u) {");
        ++indent;
        Line("const ulong " + prefix + "p = aps5_bda_lookup(aps5_b, " + prefix + "g, 4u, " + pc + ", " + Decimal(BdaAbi::Write) + "u, true);");
        Line("if (" + prefix + "p != 0ul) {");
        ++indent;
        DeviceAtomicStatement(prefix, prefix + "g", std::string(result ? name + " = " : "") + operation + ";");
        --indent;
        Line("    aps5_bda_note(aps5_b, " + prefix + "g);");
        Line("}");
        --indent;
        Line("}");
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    std::string BufferGuestAddress(const IrValue& handle, const std::string& offset) {
        const auto baseHigh = GcnGuestShaders() ? "(" + Arg(handle, 1) + " & " + Hex(GcnBufferWord1Mask) + ")" : Arg(handle, 1);
        return "(ulong(" + Arg(handle, 0) + ") | (ulong(extract_bits(" + baseHigh + ", 0u, 16u)) << 32u)) + ulong(" + offset + ")";
    }

    void RequireBufferAtomic64(const IrValue& instruction) const {
        RefuseNativeAtomics64(DeviceFeature::Int64Atomics);
        if (!requirements.bufferInt64AtomicsExact && !IsSplittableBufferAtomic64(&instruction)) throw std::runtime_error("MSL emitter: a 64-bit buffer atomic that cannot be split in a program without exact 64-bit atomics");
    }

    void BufferAtomic64Update(const IrValue& instruction, const MemoryInfo& memory, const std::string& prefix) {
        const auto value = Qword(instruction, instruction.ArgumentCount() - 2u);
        if (!requirements.bufferInt64AtomicsExact) {
            const char* function = instruction.Opcode() == IrOpcode::BufferAtomicOr64 ? "atomic_fetch_or_explicit" : instruction.Opcode() == IrOpcode::BufferAtomicAnd64 ? "atomic_fetch_and_explicit" : "atomic_fetch_xor_explicit";
            Line(std::string(function) + "(" + prefix + "lo, " + value + ".x, memory_order_relaxed);");
            Line(std::string(function) + "(" + prefix + "hi, " + value + ".y, memory_order_relaxed);");
            if (!AtomicBarrierDisabled()) Line(DeviceAtomicFence());
        } else {
            atomics64 = true;
            const auto opcode = instruction.Opcode();
            const bool compare = IsMslCompareSwap64(opcode);
            const MslAtomic64Operands operands{compare ? Qword(instruction, instruction.ArgumentCount() - 3u) : value, compare ? value : std::string(), memory.flushDenormals};
            LockedQword(prefix, prefix + "g", std::string(instruction.Type() != IrType::Void ? Name(instruction) + " = " : "") + MslAtomic64Words(opcode, prefix + "lo", prefix + "hi", operands) + ";");
        }
    }

    void GpuBufferAtomic64(const IrValue& instruction, const MemoryInfo& memory) {
        if (memory.kind != ResourceKind::Buffer) throw MslNotYet("buffer access of resource kind " + Decimal(static_cast<std::uint32_t>(memory.kind)));
        if (GcnGuestShaders()) throw MslNotYet("GCN buffer through a GPU descriptor");
        if (!dma || !program.Info().bdaWrites) throw std::runtime_error("MSL emitter: a buffer atomic through a GPU descriptor in a program without BDA writes");
        RequireBufferAtomic64(instruction);
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        if (handle.Opcode() != IrOpcode::GetBufferResource || handle.ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
        const auto prefix = "t" + Name(instruction) + "_";
        const auto pc = Pc(instruction);
        if (instruction.Type() != IrType::Void) Line(Declare(instruction) + " = uint2(0u);");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        GpuDescriptorSetup(instruction, handle, prefix, GpuBufferLane(), pc);
        Line("const uint2 " + prefix + "a = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset) + ", " + Arg(instruction, 3) + ", 8u);");
        Line("ulong " + prefix + "g = 0ul;");
        Line("if (!aps5_stop) " + prefix + "g = aps5_bda_move(aps5_b, " + prefix + "base, ulong(" + prefix + "a.x), false, " + pc + ", aps5_stop);");
        Line("if (!aps5_stop && " + prefix + "a.y != 0u) {");
        ++indent;
        Line("if ((" + prefix + "g & 7ul) != 0ul) {");
        Line("    aps5_bda_fault(aps5_b, " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::Unaligned)) + "u, " + prefix + "g, 8u, " + pc + ");");
        Line("    aps5_stop = true;");
        Line("} else {");
        ++indent;
        Line("const ulong " + prefix + "p = aps5_bda_lookup(aps5_b, " + prefix + "g, 8u, " + pc + ", " + Decimal(BdaAbi::Write) + "u, true);");
        Line("if (" + prefix + "p != 0ul) {");
        ++indent;
        Line("device atomic_uint* const " + prefix + "lo = aps5_device_word(" + prefix + "p);");
        Line("device atomic_uint* const " + prefix + "hi = aps5_device_word(" + prefix + "p + 4ul);");
        BufferAtomic64Update(instruction, memory, prefix);
        Line("aps5_bda_note(aps5_b, " + prefix + "g);");
        --indent;
        Line("}");
        --indent;
        Line("}");
        --indent;
        Line("}");
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    void BufferAtomic64(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        if (memory.gpuDescriptor) return GpuBufferAtomic64(instruction, memory);
        CheckBuffer(instruction, memory);
        RequireBufferAtomic64(instruction);
        const auto faultState = FaultState();
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        if (instruction.Type() != IrType::Void) Line(Declare(instruction) + " = uint2(0u);");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        ++indent;
        Line(BufferSetup(instruction, memory, prefix));
        Line("const uint2 " + prefix + "a = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset) + ", " + Arg(instruction, 3) + ", 8u);");
        Line("if (" + prefix + "a.y != 0u) {");
        ++indent;
        Line("const uint " + prefix + "byte = " + prefix + "a.x + " + prefix + "b.byteOffset;");
        Line("const uint " + prefix + "i = " + prefix + "byte >> 2u;");
        Line("const ulong " + prefix + "g = " + BufferGuestAddress(handle, prefix + "a.x") + ";");
        Line("if ((" + prefix + "byte & 7u) != 0u) {");
        Line("    aps5_bda_fault(" + faultState + ", " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::Unaligned)) + "u, " + prefix + "g, 8u, " + Pc(instruction) + ");");
        Line("    aps5_stop = true;");
        Line("} else if (" + prefix + "i + 1u < " + prefix + "b.length) {");
        ++indent;
        Line("device atomic_uint* const " + prefix + "lo = reinterpret_cast<device atomic_uint*>(" + prefix + "b.data + " + prefix + "i);");
        Line("device atomic_uint* const " + prefix + "hi = reinterpret_cast<device atomic_uint*>(" + prefix + "b.data + " + prefix + "i + 1u);");
        BufferAtomic64Update(instruction, memory, prefix);
        --indent;
        Line("}");
        --indent;
        Line("}");
        StopCheckpoint();
        --indent;
        Line("}");
        FoldStop(instruction);
    }

    void BufferAtomic(const IrValue& instruction) {
        const auto& memory = Memory(instruction);
        if (memory.gpuDescriptor) return GpuBufferAtomic(instruction, memory);
        CheckBuffer(instruction, memory);
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        const auto operation = BufferAtomicOperation(instruction, memory, "reinterpret_cast<device atomic_uint*>(" + prefix + "b.data + " + prefix + "i)", "reinterpret_cast<device atomic_int*>(" + prefix + "b.data + " + prefix + "i)", prefix + "b.data + " + prefix + "i");
        if (instruction.Type() != IrType::Void) Line(Declare(instruction) + " = 0u;");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        Line("    " + BufferSetup(instruction, memory, prefix));
        Line("    const uint2 " + prefix + "a = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset) + ", " + Arg(instruction, 3) + ", 4u);");
        Line("    const uint " + prefix + "i = (" + prefix + "a.x + " + prefix + "b.byteOffset) >> 2u;");
        Line("    if (" + prefix + "a.y != 0u && " + prefix + "i < " + prefix + "b.length) {");
        indent += 2u;
        if (requirements.bufferInt64AtomicsExact) Line("const ulong " + prefix + "g = " + BufferGuestAddress(*instruction.Argument(0)->Resolve(), prefix + "a.x") + ";");
        DeviceAtomicStatement(prefix, prefix + "g", std::string(instruction.Type() != IrType::Void ? name + " = " : "") + operation + ";");
        indent -= 2u;
        Line("    }");
        Line("}");
    }

    std::string Shift64(const IrValue& instruction, const char* op) const {
        const IrValue* amount = instruction.Argument(1)->Resolve();
        const auto count = amount->HasImmediate() ? Decimal(amount->ImmediateU32() & 63u) + "ul" : "ulong(" + Arg(instruction, 1) + " & 63u)";
        const auto value = "as_type<ulong>(" + Arg(instruction, 0) + ")";
        if (std::string_view(op) == ">>>") return "as_type<uint2>(as_type<ulong>(as_type<long>(" + value + ") >> " + count + "))";
        return "as_type<uint2>(" + value + " " + op + " " + count + ")";
    }

    std::string Long(const IrValue& instruction, std::size_t index) const {
        return "as_type<ulong>(" + Arg(instruction, index) + ")";
    }

    void Atomic64(const IrValue& instruction) {
        const auto opcode = instruction.Opcode();
        if (IsImageAtomic64Opcode(opcode)) return ImageAtomic(instruction);
        if (SharedAccessOf(opcode) == SharedAccess::Atomic) return SharedAtomic64(instruction);
        if (BufferAccessOf(opcode) == BufferAccess::Atomic) return BufferAtomic64(instruction);
        AddressAtomic64(instruction);
    }

    void EmitInstruction(const IrValue& instruction) {
        if (WritesNoMslText(instruction.Opcode())) return;
        if (barriersLeft != 0u && instruction.MayHaveSideEffects() && instruction.Opcode() != IrOpcode::SetTessellationAttribute && instruction.Opcode() != IrOpcode::Barrier) throw MslNotYet("a tessellation control program with " + std::string(IrOpcodeName(instruction.Opcode())) + " before its last barrier");
        if (IsMslAtomic64(instruction.Opcode())) return Atomic64(instruction);
        const auto a = [&](std::size_t index) { return Arg(instruction, index); };
        switch (instruction.Opcode()) {
        case IrOpcode::Unreachable: throw std::runtime_error("MSL emitter: Unreachable must be lowered before emission");
        case IrOpcode::Ballot:
        case IrOpcode::ReadFirstLane:
        case IrOpcode::ReadLane:
        case IrOpcode::WriteLane:
        case IrOpcode::DppMoveU32:
        case IrOpcode::DppUpdateU32:
        case IrOpcode::Permlane16U32:
        case IrOpcode::SwizzleU32:
        case IrOpcode::BpermuteU32:
        case IrOpcode::PermuteU32:
        case IrOpcode::HalfSwapU32: return EmitCrossLane(instruction);
        case IrOpcode::GuestAcquire:
        case IrOpcode::GuestRelease:
            if (target.coherentBufferAtomics) Line("atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);");
            return;
        case IrOpcode::GetBufferResource:
        case IrOpcode::GetAddressResource:
        case IrOpcode::GetScratchResource:
        case IrOpcode::GetSrtResource:
        case IrOpcode::GetImageResource:
        case IrOpcode::GetSamplerResource:
        case IrOpcode::MakeImageAddress:
            return;
        case IrOpcode::UndefU1:
        case IrOpcode::UndefU8:
        case IrOpcode::UndefU16:
        case IrOpcode::UndefU32:
        case IrOpcode::UndefU64:
            return Define(instruction, Zero(instruction.Type()));
        case IrOpcode::GetUserData: return Define(instruction, UserData(instruction));
        case IrOpcode::GetAttribute: return Define(instruction, Attribute(instruction));
        case IrOpcode::GetInterpolationParameter: return Define(instruction, InterpolationParameter(instruction));
        case IrOpcode::SetAttribute: return Export(instruction);
        case IrOpcode::GetBuiltin: return Define(instruction, Builtin(instruction.Argument(0)->Resolve()->ImmediateU32(), instruction.Argument(1)->Resolve()->ImmediateU32()));
        case IrOpcode::LaneId: return Define(instruction, tess.stage == MslTessellation::Stage::Control ? std::string("aps5_point") : SubgroupLane());
        case IrOpcode::GetTessellationAttribute: return TessellationGet(instruction);
        case IrOpcode::SetTessellationAttribute: return TessellationSet(instruction);
        case IrOpcode::BitCastU32F32: return Define(instruction, Unsigned(a(0)));
        case IrOpcode::BitCastF32U32: return Define(instruction, "as_type<float>(" + a(0) + ")");
        case IrOpcode::ConvertU16U32: return Define(instruction, "(" + a(0) + " & 0xffffu)");
        case IrOpcode::ConvertU8U32: return Define(instruction, "(" + a(0) + " & 0xffu)");
        case IrOpcode::ConvertU32U16:
        case IrOpcode::ConvertU32U8: return Define(instruction, a(0));
        case IrOpcode::ConvertS32F32: return Define(instruction, Unsigned("int(" + a(0) + ")"));
        case IrOpcode::ConvertU32F32: return Define(instruction, "uint(" + a(0) + ")");
        case IrOpcode::ConvertF32S32: return Define(instruction, "float(" + Signed(a(0)) + ")");
        case IrOpcode::ConvertF32U32: return Define(instruction, "float(" + a(0) + ")");
        case IrOpcode::CompositeConstructU64:
        case IrOpcode::CompositeConstructU32x2: return Define(instruction, "uint2(" + a(0) + ", " + a(1) + ")");
        case IrOpcode::CompositeConstructU32x3: return Define(instruction, "uint3(" + a(0) + ", " + a(1) + ", " + a(2) + ")");
        case IrOpcode::CompositeConstructU32x4: return Define(instruction, "uint4(" + a(0) + ", " + a(1) + ", " + a(2) + ", " + a(3) + ")");
        case IrOpcode::CompositeConstructF32x2: return Define(instruction, "float2(" + a(0) + ", " + a(1) + ")");
        case IrOpcode::CompositeExtractU64:
        case IrOpcode::CompositeExtractU32x2:
        case IrOpcode::CompositeExtractU32x3:
        case IrOpcode::CompositeExtractU32x4: {
            const auto index = instruction.Argument(1)->Resolve()->ImmediateU32();
            if (index > 3u) throw std::runtime_error("MSL emitter: composite index out of range");
            return Define(instruction, a(0) + "[" + Decimal(index) + "]");
        }
        case IrOpcode::BitFieldInsert: return Define(instruction, "insert_bits(" + a(0) + ", " + a(1) + ", " + a(2) + ", " + a(3) + ")");
        case IrOpcode::BitFieldUExtract: return Define(instruction, "extract_bits(" + a(0) + ", " + a(1) + ", " + a(2) + ")");
        case IrOpcode::BitFieldSExtract: return Define(instruction, Unsigned("extract_bits(" + Signed(a(0)) + ", " + a(1) + ", " + a(2) + ")"));
        case IrOpcode::SelectU1:
        case IrOpcode::SelectU32:
        case IrOpcode::SelectF32: return Define(instruction, "(" + a(0) + " ? " + a(1) + " : " + a(2) + ")");
        case IrOpcode::IAdd32: return Define(instruction, Binary(instruction, "+"));
        case IrOpcode::ISub32: return Define(instruction, Binary(instruction, "-"));
        case IrOpcode::IMul32: return Define(instruction, Binary(instruction, "*"));
        case IrOpcode::UDiv32: return Define(instruction, Binary(instruction, "/"));
        case IrOpcode::IAddCarry32: return Define(instruction, "uint2(" + a(0) + " + " + a(1) + ", (" + a(0) + " + " + a(1) + ") < " + a(0) + " ? 1u : 0u)");
        case IrOpcode::IAdd64: return Define(instruction, "as_type<uint2>(" + Long(instruction, 0) + " + " + Long(instruction, 1) + ")");
        case IrOpcode::ISub64: return Define(instruction, "as_type<uint2>(" + Long(instruction, 0) + " - " + Long(instruction, 1) + ")");
        case IrOpcode::IMul64: return Define(instruction, "as_type<uint2>(" + Long(instruction, 0) + " * " + Long(instruction, 1) + ")");
        case IrOpcode::SMulHi: return Define(instruction, Unsigned("mulhi(" + Signed(a(0)) + ", " + Signed(a(1)) + ")"));
        case IrOpcode::UMulHi: return Define(instruction, "mulhi(" + a(0) + ", " + a(1) + ")");
        case IrOpcode::IAbs32: return Define(instruction, "(" + Signed(a(0)) + " < 0 ? (0u - " + a(0) + ") : " + a(0) + ")");
        case IrOpcode::ShiftLeftLogical32: return Define(instruction, Binary(instruction, "<<"));
        case IrOpcode::ShiftRightLogical32: return Define(instruction, Binary(instruction, ">>"));
        case IrOpcode::ShiftRightArithmetic32: return Define(instruction, Unsigned("(" + Signed(a(0)) + " >> " + a(1) + ")"));
        case IrOpcode::ShiftLeftLogical64: return Define(instruction, Shift64(instruction, "<<"));
        case IrOpcode::ShiftRightLogical64: return Define(instruction, Shift64(instruction, ">>"));
        case IrOpcode::ShiftRightArithmetic64: return Define(instruction, Shift64(instruction, ">>>"));
        case IrOpcode::BitwiseAnd32: return Define(instruction, Binary(instruction, "&"));
        case IrOpcode::BitwiseAnd64: return Define(instruction, Binary(instruction, "&"));
        case IrOpcode::BitwiseOr32: return Define(instruction, Binary(instruction, "|"));
        case IrOpcode::BitwiseXor32: return Define(instruction, Binary(instruction, "^"));
        case IrOpcode::BitwiseNot32: return Define(instruction, "(~" + a(0) + ")");
        case IrOpcode::BitReverse32: return Define(instruction, "reverse_bits(" + a(0) + ")");
        case IrOpcode::BitCount32: return Define(instruction, "popcount(" + a(0) + ")");
        case IrOpcode::BitCount64: return Define(instruction, "(popcount(" + a(0) + ".x) + popcount(" + a(0) + ".y))");
        case IrOpcode::WqmU64: {
            const auto name = Name(instruction);
            Line("const uint2 " + name + "_m = " + a(0) + " | (" + a(0) + " >> 1u);");
            Line("const uint2 " + name + "_q = " + name + "_m | (" + name + "_m >> 2u);");
            return Define(instruction, "((" + name + "_q & 0x11111111u) * 0xfu)");
        }
        case IrOpcode::LoadSplitState: return Define(instruction, SplitWord(instruction));
        case IrOpcode::StoreSplitState: return Line("if (" + a(2) + ") " + SplitWord(instruction) + " = " + a(1) + ";");
        case IrOpcode::SplitStateGuard: return FaultWords(a(0), a(1), a(2), a(3), "0u", BdaAbi::FaultReason::SplitState);
        case IrOpcode::WindowLaneGuard: return FaultWords(SubgroupLane() + " == (" + a(4) + " & " + Hex(program.WaveSize() - 1u) + ") && " + a(0) + " == " + a(3) + " && " + a(1) + " != " + a(2), a(3), a(4), a(1), "0u", BdaAbi::FaultReason::WindowLaneSpill);
        case IrOpcode::UnlinkedCall:
            FaultWords({}, a(0), a(1), "0u", a(2), BdaAbi::FaultReason::UnlinkedCall);
            Line("aps5_stop = true;");
            StopCheckpoint();
            FoldStop(instruction);
            return;
        case IrOpcode::DescriptorFault: {
            if (!faults || !faultBuffer) throw std::runtime_error("MSL emitter: reports an invalid descriptor without a fault buffer");
            const auto state = dma ? std::string("aps5_b") : "aps5_bda{aps5_fault, 0u, aps5_fault, " + Hex(static_cast<std::uint32_t>(program.Resources().stage)) + ", 0u}";
            Line("if (" + a(0) + ") aps5_bda_fault(" + state + ", " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::InvalidDescriptor)) + "u, ulong(" + a(1) + ") | (ulong(" + a(2) + ") << 32u), 0u, " + a(3) + ");");
            return;
        }
        case IrOpcode::FindUMsb32: return Define(instruction, "aps5_find_umsb(" + a(0) + ")");
        case IrOpcode::FindUMsb64: return Define(instruction, "(" + a(0) + ".y != 0u ? aps5_find_umsb(" + a(0) + ".y) + 32u : aps5_find_umsb(" + a(0) + ".x))");
        case IrOpcode::FindILsb32: return Define(instruction, "aps5_find_ilsb(" + a(0) + ")");
        case IrOpcode::SMin32: return Define(instruction, MinMax(a(0), a(1), true, false));
        case IrOpcode::SMax32: return Define(instruction, MinMax(a(0), a(1), true, true));
        case IrOpcode::UMin32: return Define(instruction, MinMax(a(0), a(1), false, false));
        case IrOpcode::UMax32: return Define(instruction, MinMax(a(0), a(1), false, true));
        case IrOpcode::SMinTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), true, false), a(2), true, false));
        case IrOpcode::SMaxTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), true, true), a(2), true, true));
        case IrOpcode::UMinTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), false, false), a(2), false, false));
        case IrOpcode::UMaxTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), false, true), a(2), false, true));
        case IrOpcode::SMedTri32:
        case IrOpcode::UMedTri32: {
            const bool isSigned = instruction.Opcode() == IrOpcode::SMedTri32;
            const auto minimum = MinMax(MinMax(a(0), a(1), isSigned, false), a(2), isSigned, false);
            const auto maximum = MinMax(MinMax(a(0), a(1), isSigned, true), a(2), isSigned, true);
            return Define(instruction, "(((" + a(0) + " + " + a(1) + ") + " + a(2) + ") - " + minimum + " - " + maximum + ")");
        }
        case IrOpcode::SLessThan32: return Define(instruction, "(" + Signed(a(0)) + " < " + Signed(a(1)) + ")");
        case IrOpcode::SLessThanEqual32: return Define(instruction, "(" + Signed(a(0)) + " <= " + Signed(a(1)) + ")");
        case IrOpcode::SGreaterThan32: return Define(instruction, "(" + Signed(a(0)) + " > " + Signed(a(1)) + ")");
        case IrOpcode::SGreaterThanEqual32: return Define(instruction, "(" + Signed(a(0)) + " >= " + Signed(a(1)) + ")");
        case IrOpcode::ULessThan32: return Define(instruction, Binary(instruction, "<"));
        case IrOpcode::ULessThanEqual32: return Define(instruction, Binary(instruction, "<="));
        case IrOpcode::UGreaterThan32: return Define(instruction, Binary(instruction, ">"));
        case IrOpcode::UGreaterThanEqual32: return Define(instruction, Binary(instruction, ">="));
        case IrOpcode::IEqual32: return Define(instruction, Binary(instruction, "=="));
        case IrOpcode::INotEqual32: return Define(instruction, Binary(instruction, "!="));
        case IrOpcode::IEqual64: return Define(instruction, "all(" + a(0) + " == " + a(1) + ")");
        case IrOpcode::INotEqual64: return Define(instruction, "any(" + a(0) + " != " + a(1) + ")");
        case IrOpcode::ULessThan64: return Define(instruction, "(" + Long(instruction, 0) + " < " + Long(instruction, 1) + ")");
        case IrOpcode::UGreaterThan64: return Define(instruction, "(" + Long(instruction, 0) + " > " + Long(instruction, 1) + ")");
        case IrOpcode::SLessThan64: return Define(instruction, "(as_type<long>(" + a(0) + ") < as_type<long>(" + a(1) + "))");
        case IrOpcode::LogicalOr: return Define(instruction, Binary(instruction, "||"));
        case IrOpcode::LogicalAnd: return Define(instruction, Binary(instruction, "&&"));
        case IrOpcode::LogicalXor: return Define(instruction, Binary(instruction, "!="));
        case IrOpcode::LogicalNot: return Define(instruction, "(!" + a(0) + ")");
        case IrOpcode::FPOrdEqual32: return Define(instruction, Binary(instruction, "=="));
        case IrOpcode::FPUnordEqual32: return Define(instruction, "(!aps5_ordered(" + a(0) + ", " + a(1) + ") || " + a(0) + " == " + a(1) + ")");
        case IrOpcode::FPOrdNotEqual32: return Define(instruction, "(" + a(0) + " != " + a(1) + " && aps5_ordered(" + a(0) + ", " + a(1) + "))");
        case IrOpcode::FPUnordNotEqual32: return Define(instruction, Binary(instruction, "!="));
        case IrOpcode::FPOrdLessThan32: return Define(instruction, "(" + a(0) + " < " + a(1) + " && aps5_ordered(" + a(0) + ", " + a(1) + "))");
        case IrOpcode::FPUnordLessThan32: return Define(instruction, "(!(" + a(0) + " >= " + a(1) + "))");
        case IrOpcode::FPOrdGreaterThan32: return Define(instruction, "(" + a(0) + " > " + a(1) + " && aps5_ordered(" + a(0) + ", " + a(1) + "))");
        case IrOpcode::FPUnordGreaterThan32: return Define(instruction, "(!(" + a(0) + " <= " + a(1) + "))");
        case IrOpcode::FPOrdLessThanEqual32: return Define(instruction, Binary(instruction, "<="));
        case IrOpcode::FPUnordLessThanEqual32: return Define(instruction, "(!(" + a(0) + " > " + a(1) + "))");
        case IrOpcode::FPOrdGreaterThanEqual32: return Define(instruction, Binary(instruction, ">="));
        case IrOpcode::FPUnordGreaterThanEqual32: return Define(instruction, "(!(" + a(0) + " < " + a(1) + "))");
        case IrOpcode::FPIsNan32: return Define(instruction, "aps5_nan_bits(" + Unsigned(a(0)) + ")");
        case IrOpcode::FPAdd64:
        case IrOpcode::FPMul64:
        case IrOpcode::FPFma64:
        case IrOpcode::FPFmaScale64:
        case IrOpcode::FPFmaScale32:
        case IrOpcode::FPMin64:
        case IrOpcode::FPMax64:
        case IrOpcode::FPSaturate64:
        case IrOpcode::FPLdexp64:
        case IrOpcode::FPRoundEven64:
        case IrOpcode::FPFloor64:
        case IrOpcode::FPCeil64:
        case IrOpcode::FPTrunc64:
        case IrOpcode::FPFract64:
        case IrOpcode::FPFrexpMant64:
        case IrOpcode::FPFrexpExp64:
        case IrOpcode::FPRcp64:
        case IrOpcode::FPRsq64:
        case IrOpcode::FPSqrt64:
        case IrOpcode::FPTrigPreop64:
        case IrOpcode::ConvertF32F64:
        case IrOpcode::ConvertF64F32:
        case IrOpcode::ConvertF64S32:
        case IrOpcode::ConvertF64U32:
        case IrOpcode::ConvertS32F64:
        case IrOpcode::ConvertU32F64: return Float64(instruction);
        case IrOpcode::FPAdd32: return Define(instruction, FAdd(a(0), a(1)));
        case IrOpcode::FPSub32: return Define(instruction, FSub(a(0), a(1)));
        case IrOpcode::FPMul32: return Define(instruction, FMul(a(0), a(1)));
        case IrOpcode::ConvertF16F32: return Define(instruction, NarrowHalfNans() ? "aps5_f16_rte_narrow(" + a(0) + ")" : "aps5_f16_rte(" + a(0) + ")");
        case IrOpcode::ConvertF32F16: return Define(instruction, WidenHalf(instruction, a(0)));
        case IrOpcode::FPMul16x2:
            if (target.fusedExactArithmetic) return Define(instruction, "as_type<uint>(fma(as_type<half2>(" + a(0) + "), as_type<half2>(" + a(1) + "), as_type<half2>(0x80008000u)))");
            return Define(instruction, "as_type<uint>(" + Exact("spvFMul", "as_type<half2>(" + a(0) + ")", "as_type<half2>(" + a(1) + ")", "*") + ")");
        case IrOpcode::FPFma16x2:
            if (std::ranges::find(target.supportedCapabilities, DeviceFeature::FMA) == target.supportedCapabilities.end()) throw MslNotYet("packed f16 fma without FMAKHR");
            return Define(instruction, "as_type<uint>(fma(as_type<half2>(" + a(0) + "), as_type<half2>(" + a(1) + "), as_type<half2>(" + a(2) + ")))");
        case IrOpcode::LoadVectorWindow:
        case IrOpcode::StoreVectorWindow: {
            const auto size = program.Metadata().vectorWindowSize;
            if (size == 0u) throw std::runtime_error("MSL emitter: a vector window access in a program without a window");
            usesWindow = true;
            const auto window = "aps5_window_h" + Decimal(half);
            const IrValue* index = instruction.Argument(0)->Resolve();
            if (index->HasImmediate() && index->ImmediateU32() < size) {
                const auto element = window + "[" + Decimal(index->ImmediateU32()) + "]";
                if (instruction.Opcode() == IrOpcode::LoadVectorWindow) return Define(instruction, element);
                Line(element + " = " + a(1) + ";");
                return;
            }
            const auto at = a(0);
            if (instruction.Opcode() == IrOpcode::LoadVectorWindow) return Define(instruction, "(" + at + " < " + Hex(size) + " ? " + window + "[" + at + "] : 0u)");
            Line("if (" + at + " < " + Hex(size) + ") " + window + "[" + at + "] = " + a(1) + ";");
            return;
        }
        case IrOpcode::FPCmpClass32: return Define(instruction, "aps5_class(" + a(0) + ", " + a(1) + ")");
        case IrOpcode::FPRecipSqrt32: return Define(instruction, "rsqrt(" + a(0) + ")");
        case IrOpcode::FPSqrt: return Define(instruction, "sqrt(" + a(0) + ")");
        case IrOpcode::FPSin: return Trig(instruction, true);
        case IrOpcode::FPLog2: return Log2(instruction);
        case IrOpcode::GetShaderBase: return Define(instruction, Zero(instruction.Type()));
        case IrOpcode::ImageBvhIntersectRay: return BvhIntersectRay(instruction);
        case IrOpcode::FPExp2: return Define(instruction, "exp2(" + Arg(instruction, 0) + ")");
        case IrOpcode::FPCos: return Trig(instruction, false);
        case IrOpcode::FPMedTri32: return Define(instruction, "aps5_med3(" + a(0) + ", " + a(1) + ", " + a(2) + ")");
        case IrOpcode::BitCastF16U16:
        case IrOpcode::BitCastU16F16: return Define(instruction, a(0));
        case IrOpcode::PackHalf2x16: {
            const char* convert = NarrowHalfNans() ? "aps5_f16_rte_narrow((" : "aps5_f16_rte((";
            return Define(instruction, "(" + std::string(convert) + a(0) + ").x) | (" + convert + a(0) + ").y) << 16u))");
        }
        case IrOpcode::PackFloat2x16Rtz: {
            const char* convert = NarrowHalfNans() ? "aps5_f16_rtz_narrow(" : "aps5_f16_rtz(";
            return Define(instruction, "(" + std::string(convert) + a(0) + ") | (" + convert + a(1) + ") << 16u))");
        }
        case IrOpcode::SplatLowU16x2: return Define(instruction, "((" + a(0) + " & 0xffffu) * 0x10001u)");
        case IrOpcode::IAdd16x2: return Define(instruction, "as_type<uint>(ushort2(as_type<ushort2>(" + a(0) + ") + as_type<ushort2>(" + a(1) + ")))");
        case IrOpcode::ISub16x2: return Define(instruction, "as_type<uint>(ushort2(as_type<ushort2>(" + a(0) + ") - as_type<ushort2>(" + a(1) + ")))");
        case IrOpcode::IMul16x2: return Define(instruction, "as_type<uint>(ushort2(as_type<ushort2>(" + a(0) + ") * as_type<ushort2>(" + a(1) + ")))");
        case IrOpcode::ShiftLeftLogical16x2: return Define(instruction, "as_type<uint>(ushort2(as_type<ushort2>(" + a(0) + ") << (as_type<ushort2>(" + a(1) + ") & ushort2(15))))");
        case IrOpcode::ShiftRightLogical16x2: return Define(instruction, "as_type<uint>(ushort2(as_type<ushort2>(" + a(0) + ") >> (as_type<ushort2>(" + a(1) + ") & ushort2(15))))");
        case IrOpcode::ShiftRightArithmetic16x2: return Define(instruction, "as_type<uint>(short2(as_type<short2>(" + a(0) + ") >> short2(as_type<ushort2>(" + a(1) + ") & ushort2(15))))");
        case IrOpcode::SMin16x2: return Define(instruction, "as_type<uint>(min(as_type<short2>(" + a(0) + "), as_type<short2>(" + a(1) + ")))");
        case IrOpcode::SMax16x2: return Define(instruction, "as_type<uint>(max(as_type<short2>(" + a(0) + "), as_type<short2>(" + a(1) + ")))");
        case IrOpcode::UMin16x2: return Define(instruction, "as_type<uint>(min(as_type<ushort2>(" + a(0) + "), as_type<ushort2>(" + a(1) + ")))");
        case IrOpcode::UMax16x2: return Define(instruction, "as_type<uint>(max(as_type<ushort2>(" + a(0) + "), as_type<ushort2>(" + a(1) + ")))");
        case IrOpcode::FPAdd16x2: return Define(instruction, "as_type<uint>(" + Exact("spvFAdd", "as_type<half2>(" + a(0) + ")", "as_type<half2>(" + a(1) + ")", "+") + ")");
        case IrOpcode::NanPropagateF32: return NanPropagate(instruction);
        case IrOpcode::FPRecip32:
        case IrOpcode::FPRecipIFlag32:
            if (std::getenv("APS5_EXACT_RCP") != nullptr) {
                exactReciprocal = true;
                return Define(instruction, "aps5_rcp(" + a(0) + ")");
            }
            return Define(instruction, "(1.0f / " + a(0) + ")");
        case IrOpcode::FPFma32: return Define(instruction, "aps5_fma(" + a(0) + ", " + a(1) + ", " + a(2) + ")");
        case IrOpcode::FPInterpolateF32:
        case IrOpcode::FPInterpolateF16: {
            const IrValue* mode = instruction.Argument(3)->Resolve();
            if (!mode->HasImmediate()) throw std::runtime_error("MSL emitter: an interpolation mode is not a constant");
            interpolates = true;
            return Define(instruction, "aps5_interpolate(" + a(0) + ", " + a(1) + ", " + a(2) + ", " + (instruction.Opcode() == IrOpcode::FPInterpolateF16 ? "true" : "false") + ", " + Hex(mode->ImmediateU32()) + ")");
        }
        case IrOpcode::FPMad32: return Define(instruction, FAdd(FMul(a(0), a(1)), a(2)));
        case IrOpcode::FPAbs32: return Define(instruction, "abs(" + a(0) + ")");
        case IrOpcode::FPNeg32: return Define(instruction, "(-" + a(0) + ")");
        case IrOpcode::FPMin32: return Define(instruction, FMinMax(instruction, 0, 1, false));
        case IrOpcode::FPMax32: return Define(instruction, FMinMax(instruction, 0, 1, true));
        case IrOpcode::FPMinTri32: return Define(instruction, "aps5_fminmax(aps5_fminmax(" + a(0) + ", " + a(1) + ", false), " + a(2) + ", false)");
        case IrOpcode::FPMaxTri32: return Define(instruction, "aps5_fminmax(aps5_fminmax(" + a(0) + ", " + a(1) + ", true), " + a(2) + ", true)");
        case IrOpcode::FPSaturate32: {
            const auto bits = Unsigned(a(0));
            return Define(instruction, "as_type<float>((" + bits + " - 1u) < 0x7f800000u ? min(" + bits + ", 0x3f800000u) : 0u)");
        }
        case IrOpcode::FPRoundEven32: return Define(instruction, "rint(" + a(0) + ")");
        case IrOpcode::FPFloor32: return Define(instruction, "floor(" + a(0) + ")");
        case IrOpcode::FPCeil32: return Define(instruction, "ceil(" + a(0) + ")");
        case IrOpcode::FPTrunc32: return Define(instruction, "trunc(" + a(0) + ")");
        case IrOpcode::FPFract32: {
            const auto name = Name(instruction);
            Line("const float " + name + "_f = fract(abs(" + a(0) + "));");
            return Define(instruction, "((" + a(0) + " < 0.0f && " + name + "_f != 0.0f) ? " + FSub("1.0f", name + "_f") + " : " + name + "_f)");
        }
        case IrOpcode::ReadConst: return ReadConst(instruction);
        case IrOpcode::ReadConstBuffer: return ReadConstBuffer(instruction);
        case IrOpcode::ImageRead: return ImageRead(instruction);
        case IrOpcode::ImageQueryDimensions: return ImageQueryDimensions(instruction);
        case IrOpcode::ImageQueryLod: return ImageQueryLod(instruction);
        case IrOpcode::ImageWrite: return ImageWrite(instruction);
        case IrOpcode::ImageAtomicSwap32:
        case IrOpcode::ImageAtomicCmpSwap32:
        case IrOpcode::ImageAtomicFCmpSwap32:
        case IrOpcode::ImageAtomicIAdd32:
        case IrOpcode::ImageAtomicISub32:
        case IrOpcode::ImageAtomicSMin32:
        case IrOpcode::ImageAtomicUMin32:
        case IrOpcode::ImageAtomicFMin32:
        case IrOpcode::ImageAtomicSMax32:
        case IrOpcode::ImageAtomicUMax32:
        case IrOpcode::ImageAtomicFMax32:
        case IrOpcode::ImageAtomicAnd32:
        case IrOpcode::ImageAtomicOr32:
        case IrOpcode::ImageAtomicXor32:
        case IrOpcode::ImageAtomicInc32:
        case IrOpcode::ImageAtomicDec32: return ImageAtomic(instruction);
        case IrOpcode::ImageSampleRaw:
        case IrOpcode::ImageGatherRaw: return ImageSample(instruction);
        case IrOpcode::SharedAtomicIAdd32:
        case IrOpcode::SharedAtomicISub32:
        case IrOpcode::SharedAtomicSMin32:
        case IrOpcode::SharedAtomicUMin32:
        case IrOpcode::SharedAtomicSMax32:
        case IrOpcode::SharedAtomicUMax32:
        case IrOpcode::SharedAtomicAnd32:
        case IrOpcode::SharedAtomicOr32:
        case IrOpcode::SharedAtomicXor32: return SharedAtomic(instruction);
        case IrOpcode::DataAppend:
        case IrOpcode::DataConsume:
        case IrOpcode::DataOrderedCount:
        case IrOpcode::DataOrderedSwap: return DataCounter(instruction);
        case IrOpcode::SharedAtomicFMin32:
        case IrOpcode::SharedAtomicSwap32:
        case IrOpcode::SharedAtomicInc32:
        case IrOpcode::SharedAtomicDec32:
        case IrOpcode::SharedAtomicRsub32:
        case IrOpcode::SharedAtomicFAdd32:
        case IrOpcode::SharedAtomicCmpst32:
        case IrOpcode::SharedAtomicCmpstF32:
        case IrOpcode::SharedAtomicMskor32:
        case IrOpcode::SharedAtomicWrap32:
        case IrOpcode::SharedAtomicFMax32: return SharedFloatAtomic(instruction);
        case IrOpcode::LoadSharedU8: return SharedLoad(instruction, 8u, 1u);
        case IrOpcode::LoadSharedU16: return SharedLoad(instruction, 16u, 1u);
        case IrOpcode::LoadSharedU32: return SharedLoad(instruction, 32u, 1u);
        case IrOpcode::LoadSharedU32x2: return SharedLoad(instruction, 32u, 2u);
        case IrOpcode::LoadSharedU32x3: return SharedLoad(instruction, 32u, 3u);
        case IrOpcode::LoadSharedU32x4: return SharedLoad(instruction, 32u, 4u);
        case IrOpcode::WriteSharedU8: return LdsSubwordStore(instruction, 8u);
        case IrOpcode::WriteSharedU16: return LdsSubwordStore(instruction, 16u);
        case IrOpcode::WriteSharedU32: return SharedStore(instruction, 1u);
        case IrOpcode::WriteSharedU32x2: return SharedStore(instruction, 2u);
        case IrOpcode::WriteSharedU32x3: return SharedStore(instruction, 3u);
        case IrOpcode::WriteSharedU32x4: return SharedStore(instruction, 4u);
        case IrOpcode::MeshAllocate:
            Line("if (" + Builtin(static_cast<std::uint32_t>(StageInputKind::LocalInvocationIndex), 0u) + " == 0u) aps5_mesh[" + Decimal(half) + "].request = uint2(extract_bits(" + Arg(instruction, 0) + ", 0u, 10u), extract_bits(" + Arg(instruction, 0) + ", 12u, 11u));");
            return;
        case IrOpcode::MeshDrawParameter: return Define(instruction, MeshDrawWord(instruction.Argument(0)->Resolve()->ImmediateU32()));
        case IrOpcode::MeshArgument: return Define(instruction, "((" + MeshDrawWord(MeshArgumentAddressDword) + " | " + MeshDrawWord(MeshArgumentAddressDword + 1u) + ") != 0u ? " + MeshArgument(Hex(instruction.Argument(0)->Resolve()->ImmediateU32())) + " : 0u)");
        case IrOpcode::MeshRestartStart: return Define(instruction, "(" + Arg(instruction, 1) + " ? " + MeshArgument(Hex(MeshRestartTableDword) + " + min(" + Arg(instruction, 0) + ", " + MeshArgument(Hex(MeshRestartLengthDword)) + " - 1u)") + " : 0u)");
        case IrOpcode::Barrier:
            if (tess.stage == MslTessellation::Stage::Control) return TessellationBarrier();
            if (vertexStage) {
                if (!VertexBarrierOrdersNothing(program, instruction)) throw MslNotYet("s_barrier in a vertex function that accesses LDS or GDS or writes memory");
                return;
            }
            if (half == 0u) Line(LdsText("threadgroup_barrier(mem_flags::mem_threadgroup);"));
            return;
        case IrOpcode::LoadAddressU8: return AddressLoad(instruction, 8u, 1u);
        case IrOpcode::LoadAddressU16: return AddressLoad(instruction, 16u, 1u);
        case IrOpcode::LoadAddressU32: return AddressLoad(instruction, 32u, 1u);
        case IrOpcode::LoadAddressU32x2: return AddressLoad(instruction, 32u, 2u);
        case IrOpcode::LoadAddressU32x3: return AddressLoad(instruction, 32u, 3u);
        case IrOpcode::LoadAddressU32x4: return AddressLoad(instruction, 32u, 4u);
        case IrOpcode::StoreAddressU8: return AddressStore(instruction, 8u, 1u);
        case IrOpcode::StoreAddressU16: return AddressStore(instruction, 16u, 1u);
        case IrOpcode::StoreAddressU32: return AddressStore(instruction, 32u, 1u);
        case IrOpcode::StoreAddressU32x2: return AddressStore(instruction, 32u, 2u);
        case IrOpcode::StoreAddressU32x3: return AddressStore(instruction, 32u, 3u);
        case IrOpcode::StoreAddressU32x4: return AddressStore(instruction, 32u, 4u);
        case IrOpcode::AddressAtomicSwap32:
        case IrOpcode::AddressAtomicCmpSwap32:
        case IrOpcode::AddressAtomicIAdd32:
        case IrOpcode::AddressAtomicISub32:
        case IrOpcode::AddressAtomicSMin32:
        case IrOpcode::AddressAtomicUMin32:
        case IrOpcode::AddressAtomicSMax32:
        case IrOpcode::AddressAtomicUMax32:
        case IrOpcode::AddressAtomicAnd32:
        case IrOpcode::AddressAtomicOr32:
        case IrOpcode::AddressAtomicXor32:
        case IrOpcode::AddressAtomicInc32:
        case IrOpcode::AddressAtomicDec32:
        case IrOpcode::AddressAtomicUSubSat32:
        case IrOpcode::AddressAtomicFMin32:
        case IrOpcode::AddressAtomicFMax32:
        case IrOpcode::AddressAtomicFCmpSwap32: return AddressAtomic(instruction);
        case IrOpcode::LoadBufferU8:
        case IrOpcode::LoadBufferU16:
        case IrOpcode::LoadBufferU32: return BufferLoad(instruction, 1u);
        case IrOpcode::LoadBufferU32x2: return BufferLoad(instruction, 2u);
        case IrOpcode::LoadBufferU32x3: return BufferLoad(instruction, 3u);
        case IrOpcode::LoadBufferU32x4: return BufferLoad(instruction, 4u);
        case IrOpcode::StoreBufferU8:
        case IrOpcode::StoreBufferU16:
        case IrOpcode::StoreBufferU32: return BufferStore(instruction, 1u);
        case IrOpcode::BufferAtomicSwap32:
        case IrOpcode::BufferAtomicIAdd32:
        case IrOpcode::BufferAtomicISub32:
        case IrOpcode::BufferAtomicSMin32:
        case IrOpcode::BufferAtomicUMin32:
        case IrOpcode::BufferAtomicSMax32:
        case IrOpcode::BufferAtomicUMax32:
        case IrOpcode::BufferAtomicAnd32:
        case IrOpcode::BufferAtomicOr32:
        case IrOpcode::BufferAtomicXor32:
        case IrOpcode::BufferAtomicFMin32:
        case IrOpcode::BufferAtomicFMax32:
        case IrOpcode::BufferAtomicInc32:
        case IrOpcode::BufferAtomicDec32:
        case IrOpcode::BufferAtomicUSubSat32:
        case IrOpcode::BufferAtomicFCmpSwap32:
        case IrOpcode::BufferAtomicCmpSwap32: return BufferAtomic(instruction);
        case IrOpcode::StoreBufferU32x2: return BufferStore(instruction, 2u);
        case IrOpcode::StoreBufferU32x3: return BufferStore(instruction, 3u);
        case IrOpcode::StoreBufferU32x4: return BufferStore(instruction, 4u);
        default:
            throw MslNotYet("opcode " + std::string(IrOpcodeName(instruction.Opcode())));
        }
    }

    std::string PixelAttribute(std::uint32_t attribute, std::uint32_t channel) const {
        const auto& pixel = *inputInfo.pixel;
        if (pixel.InputIsDefault(attribute)) return Hex(pixel.InputDefaultBits(attribute, channel & 3u));
        const auto slot = parameterSlots.find(attribute);
        if (slot == parameterSlots.end()) return "0u";
        return "as_type<uint>(aps5_in.p" + Decimal(slot->second) + "." + "xyzw"[channel & 3u] + ")";
    }

    std::string InterpolationParameter(const IrValue& instruction) const {
        if (!pixelStage) throw std::runtime_error("MSL emitter: an interpolation parameter outside a pixel function");
        const auto attribute = instruction.Argument(0)->Resolve()->ImmediateU32();
        const auto channel = instruction.Argument(1)->Resolve()->ImmediateU32();
        const auto mode = instruction.Argument(2)->Resolve()->ImmediateU32();
        const auto& pixel = *inputInfo.pixel;
        const auto missing = mode == 2u ? Hex(pixel.InputDefaultBits(attribute, channel & 3u)) : std::string("0u");
        if (attribute >= pixel.inputNum || pixel.InputIsDefault(attribute)) return missing;
        if (!parameterSlots.contains(attribute)) return missing;
        return PixelAttribute(attribute, channel);
    }

    std::string Attribute(const IrValue& instruction) {
        if (pixelStage) {
            if (instruction.Flags<std::uint32_t>() == 1u) throw std::runtime_error("MSL emitter: a prepared vertex attribute in a pixel function");
            return PixelAttribute(instruction.Argument(0)->Resolve()->ImmediateU32(), instruction.Argument(1)->Resolve()->ImmediateU32());
        }
        if (!vertexStage) throw MslNotYet("opcode GetAttribute");
        const auto attribute = instruction.Argument(0)->Resolve()->ImmediateU32();
        const auto component = instruction.Argument(1)->Resolve()->ImmediateU32();
        if (instruction.Flags<std::uint32_t>() != 1u) return AttributeValue(attribute, component);
        if (!inputInfo.vertex->fetchEmbedded || component >= 4u) throw std::runtime_error("MSL emitter: invalid prepared vertex attribute");
        const auto first = PipelineSpecialization::VertexBase + attribute * PipelineSpecialization::VertexWords;
        dispatchSpecs.emplace(first + component, component + 4u);
        dispatchSpecs.emplace(first + 4u, 0x3f800000u);
        dispatchSpecs.emplace(first + 5u, 0u);
        preparedAttributes.insert(attribute);
        const auto selector = Spec(first + component);
        auto value = "(" + selector + " == 1u ? " + Spec(first + 4u) + " : 0u)";
        for (std::uint32_t channel = 0; channel < 4u; ++channel) value = "(" + selector + " == " + Hex(channel + 4u) + " ? " + AttributeValue(attribute, channel) + " : " + value + ")";
        return value;
    }

    std::string AttributeValue(std::uint32_t attribute, std::uint32_t channel) {
        const auto found = vertexAttributes.find(attribute);
        if (found == vertexAttributes.end()) return "0u";
        channel &= 3u;
        if (channel >= found->second.components) throw std::runtime_error("MSL emitter: a vertex attribute read lies beyond its input's components");
        auto value = "aps5_in.a" + Decimal(attribute);
        if (found->second.components > 1u) value += std::string(".") + "xyzw"[channel];
        return "as_type<uint>(" + value + ")";
    }

    std::string ExportVector(const std::string& data, const ExportInfo& exp) {
        std::array<std::string, 4> f32{"0.0f", "0.0f", "0.0f", "1.0f"};
        if (exp.compr) {
            for (std::uint32_t pair = 0; pair < 2u; ++pair) {
                if ((exp.en & (3u << (pair * 2u))) == 0u) continue;
                const auto unpacked = "float2(as_type<half2>(" + data + "." + "xy"[pair] + "))";
                for (std::uint32_t lane = 0; lane < 2u; ++lane) {
                    const auto component = pair * 2u + lane;
                    if ((exp.en >> component & 1u) != 0u) f32[component] = unpacked + "." + "xy"[lane];
                }
            }
        } else {
            for (std::uint32_t component = 0; component < 4u; ++component) {
                if ((exp.en >> component & 1u) != 0u) f32[component] = "as_type<float>(" + data + "." + "xyzw"[component] + ")";
            }
        }
        return "float4(" + f32[0] + ", " + f32[1] + ", " + f32[2] + ", " + f32[3] + ")";
    }

    static std::string FloatConstant(float value) {
        return "as_type<float>(" + Hex(std::bit_cast<std::uint32_t>(value)) + ")";
    }

    float InitialPointSize() const {
        const auto& vertex = *inputInfo.vertex;
        const bool fromVertex = (vertex.paClVsOutCntl & (1u << 16u)) != 0u;
        if (!fromVertex && !(vertex.pointSize > 0.0f)) throw std::runtime_error("MSL emitter: a point list without a vertex point size needs a positive PA_SU_POINT_SIZE");
        if (fromVertex && !(vertex.pointSizeMax > 0.0f)) throw std::runtime_error("MSL emitter: a vertex point size needs a positive PA_SU_POINT_MINMAX maximum");
        return fromVertex ? std::clamp(vertex.pointSize, std::max(vertex.pointSizeMin, std::numeric_limits<float>::min()), vertex.pointSizeMax) : vertex.pointSize;
    }

    void PositionExport(const std::string& name, const std::string& data, const ExportInfo& exp) {
        const auto& vertex = *inputInfo.vertex;
        Line("float4 " + name + " = " + ExportVector(data, exp) + ";");
        if (vertex.clipSpace.enabled) {
            for (std::uint32_t axis = 0; axis < 2u; ++axis) {
                const auto component = name + "." + "xy"[axis];
                Line(component + " = (" + component + " * " + FloatConstant(vertex.clipSpace.scale[axis]) + " + " + FloatConstant(vertex.clipSpace.offset[axis]) + ") / " + FloatConstant(vertex.clipSpace.halfExtent[axis]) + " - 1.0f;");
            }
        }
        if (depthRemapClip) {
            usesPush = true;
            dispatchSpecs.emplace(PipelineSpecialization::DepthRemapBase, vertex.depthRemap.mode);
            const auto mode = Spec(PipelineSpecialization::DepthRemapBase);
            const auto push = [&](std::uint32_t dword) { return "as_type<float>(aps5_push[" + Hex(DepthRemapPushOffsetBytes / 4u + dword) + "])"; };
            Line("const float " + name + "_z = " + name + ".z;");
            Line(name + ".z = " + mode + " != 0u ? " + name + "_z * " + push(0u) + " + " + name + ".w * " + push(1u) + " : " + name + "_z;");
            Line("aps5_out.clip[" + Decimal(*depthRemapClip) + "] = " + mode + " != 0u ? (" + mode + " == 2u ? " + name + ".w + " + name + "_z : " + name + "_z) : 1.0f;");
            Line("aps5_out.clip[" + Decimal(*depthRemapClip + 1u) + "] = " + mode + " != 0u ? " + name + ".w - " + name + "_z : 1.0f;");
        }
        if (zeroPositionClip) {
            Line("aps5_out.clip[" + Decimal(*zeroPositionClip) + "] = ((as_type<uint4>(" + name + ").x | as_type<uint4>(" + name + ").y | as_type<uint4>(" + name + ").z | as_type<uint4>(" + name + ").w) & 0x7fffffffu) == 0u ? -1.0f : 0.0f;");
        }
        Line(ExportMember("position") + " = " + name + ";");
    }

    void AuxPositionExport(const std::string& data, const ExportInfo& exp) {
        const auto& vertex = *inputInfo.vertex;
        for (std::uint32_t component = 0; component < 4u; ++component) {
            if ((exp.en & (1u << component)) == 0u) continue;
            const auto output = DecodePositionExportComponent(vertex.paClVsOutCntl, exp.index, component);
            const auto raw = data + "." + "xyzw"[component];
            if (output.layer || output.viewport) {
                if (output.layer) {
                    if (!writesLayer) throw std::runtime_error("MSL emitter: a layer export without a layer output");
                    Line(ExportMember("layer") + " = " + raw + " & 0x7ffu;");
                }
                if (output.viewport) {
                    if (!writesViewport) throw std::runtime_error("MSL emitter: a viewport export without a viewport output");
                    Line("aps5_out.viewport = extract_bits(" + raw + ", 16u, 4u);");
                }
                continue;
            }
            const auto value = "as_type<float>(" + raw + ")";
            if (output.pointSize) {
                if (!writesPointSize) throw std::runtime_error("MSL emitter: a point size export without a point size output");
                Line("aps5_out.point_size = " + (vertex.pointList ? "clamp(" + value + ", " + FloatConstant(std::max(vertex.pointSizeMin, std::numeric_limits<float>::min())) + ", " + FloatConstant(vertex.pointSizeMax) + ")" : value) + ";");
                continue;
            }
            if (output.cullDistance != std::numeric_limits<std::uint32_t>::max()) throw MslNotYet("cull distance");
            if (output.clipDistance != std::numeric_limits<std::uint32_t>::max()) Line("aps5_out.clip[" + Decimal(output.clipDistance) + "] = " + value + ";");
        }
    }

    std::uint32_t TargetOutputMode(std::uint32_t target) const {
        return target < ColorTargets ? inputInfo.pixel->targetOutputMode[target] : 0u;
    }

    std::string ColorExportVector(const std::string& data, const ExportInfo& exp, std::uint32_t mode, bool uintOutput) {
        if (exp.compr && !uintOutput) {
            const std::string unpack = mode == 5u ? "unpack_unorm2x16_to_float" : mode == 6u ? "unpack_snorm2x16_to_float" : "";
            std::string words;
            if (mode == 4u) {
                const auto packing = PipelineSpecialization::ExportPackingBase + exp.index;
                dispatchSpecs.emplace(packing, static_cast<std::uint32_t>(ColorExportPacking::None));
                words = "(" + Spec(packing) + " >= " + Hex(static_cast<std::uint32_t>(ColorExportPacking::Uint)) + ")";
            }
            std::array<std::string, 4> f32{"0.0f", "0.0f", "0.0f", "1.0f"};
            for (std::uint32_t pair = 0; pair < 2u; ++pair) {
                if ((exp.en & (3u << (pair * 2u))) == 0u) continue;
                const auto packed = data + "." + "xy"[pair];
                const auto unpacked = unpack.empty() ? "float2(as_type<half2>(" + packed + "))" : unpack + "(" + packed + ")";
                for (std::uint32_t lane = 0; lane < 2u; ++lane) {
                    const auto component = pair * 2u + lane;
                    if ((exp.en >> component & 1u) == 0u) continue;
                    f32[component] = unpacked + "." + "xy"[lane];
                    if (!words.empty()) f32[component] = "(" + words + " ? as_type<float>(aps5_widened_half(extract_bits(" + packed + ", " + Decimal(lane * 16u) + "u, 16u))) : " + f32[component] + ")";
                }
            }
            return "float4(" + f32[0] + ", " + f32[1] + ", " + f32[2] + ", " + f32[3] + ")";
        }
        std::array<std::string, 4> raw{"0u", "0u", "0u", uintOutput ? "1u" : "0x3f800000u"};
        const auto exported = exp.en & (mode == 1u ? 0x1u : mode == 2u || mode == 3u ? 0x3u : 0xfu);
        if (exp.compr) {
            for (std::uint32_t pair = 0; pair < 2u; ++pair) {
                if ((exp.en & (3u << (pair * 2u))) == 0u) continue;
                for (std::uint32_t lane = 0; lane < 2u; ++lane) {
                    const auto component = pair * 2u + lane;
                    if ((exp.en >> component & 1u) != 0u) raw[component] = "extract_bits(" + data + "." + "xy"[pair] + ", " + Decimal(lane * 16u) + "u, 16u)";
                }
            }
        } else {
            for (std::uint32_t component = 0; component < 4u; ++component) {
                if ((exported >> component & 1u) != 0u) raw[mode == 3u && component == 1u ? 3u : component] = data + "." + "xyzw"[component];
            }
        }
        if (uintOutput) return "uint4(" + raw[0] + ", " + raw[1] + ", " + raw[2] + ", " + raw[3] + ")";
        return "as_type<float4>(uint4(" + raw[0] + ", " + raw[1] + ", " + raw[2] + ", " + raw[3] + "))";
    }

    std::string PackExport(IrBufferFormat format, const std::string& color) const {
        const auto info = GetFormatInfo(format);
        std::string packed = "0u";
        for (std::uint32_t component = 0; component < info.componentCount; ++component) {
            const auto bits = "as_type<uint>(" + color + "[" + Decimal(component) + "])";
            auto field = FormatStoreComponent(info, component, bits);
            if (format == IrBufferFormat::Format10_11_11Float) {
                const auto mantissaBits = info.componentBits[component] - 5u;
                field = "((" + bits + " & 0x7fffffffu) > 0x7f800000u ? " + Hex((0x1fu << mantissaBits) | (1u << (mantissaBits - 1u))) + " : " + field + ")";
            }
            packed += " | (" + field + (info.componentBitOffset[component] == 0u ? std::string() : " << " + Decimal(info.componentBitOffset[component]) + "u") + ")";
        }
        return packed;
    }

    void ExportPacking(const std::string& name, std::uint32_t target, std::uint32_t mode) {
        storesImages = true;
        const auto id = PipelineSpecialization::ExportPackingBase + target;
        dispatchSpecs.emplace(id, static_cast<std::uint32_t>(ColorExportPacking::None));
        const auto packing = Spec(id);
        const auto is = [&](ColorExportPacking value) { return "(" + packing + " == " + Hex(static_cast<std::uint32_t>(value)) + ")"; };
        Line("const uint " + name + "_word = " + is(ColorExportPacking::Unorm4_4_4_4) + " ? (" + PackExport(IrBufferFormat::Format4_4_4_4UNorm, name) + ") : " + is(ColorExportPacking::Float11_11_10) + " ? (" + PackExport(IrBufferFormat::Format10_11_11Float, name) + ") : (" + PackExport(IrBufferFormat::Format11_11_10UNorm, name) + ");");
        Line("const bool " + name + "_packed = " + is(ColorExportPacking::Unorm10_11_11) + " || " + is(ColorExportPacking::Float11_11_10) + " || " + is(ColorExportPacking::Unorm4_4_4_4) + ";");
        const bool clamp = mode == 2u || mode == 4u || mode == 9u;
        const bool mask = mode == 1u;
        const auto eight = clamp ? ColorExportPacking::UintClamp8 : ColorExportPacking::UintMask8;
        const auto sixteen = clamp ? ColorExportPacking::UintClamp16 : ColorExportPacking::UintMask16;
        const auto ten = clamp ? ColorExportPacking::UintClamp10_10_10_2 : ColorExportPacking::UintMask10_10_10_2;
        const auto limit = [&](std::uint32_t tenBits) { return "(" + is(eight) + " ? 0xffu : " + is(sixteen) + " ? 0xffffu : " + is(ten) + " ? " + Hex(tenBits) + " : 0xffffffffu)"; };
        std::array<std::string, 4> components;
        for (std::uint32_t component = 0; component < 4u; ++component) {
            auto unpacked = name + "." + "xyzw"[component];
            const auto bound = limit(component == 3u ? 0x3u : 0x3ffu);
            if (clamp) unpacked = "as_type<float>(min(as_type<uint>(" + unpacked + "), " + bound + "))";
            else if (mask) unpacked = "as_type<float>(as_type<uint>(" + unpacked + ") & " + bound + ")";
            components[component] = "(" + name + "_packed ? " + (component == 0u ? "as_type<float>(" + name + "_word)" : std::string("0.0f")) + " : " + unpacked + ")";
        }
        Line(name + " = float4(" + components[0] + ", " + components[1] + ", " + components[2] + ", " + components[3] + ");");
    }

    void CombineCoverage(const std::string& own, const std::string& value) {
        Line(own + " = " + value + ";");
        Line("aps5_out.coverage = " + HostCoverage(std::string("aps5_alpha_coverage & aps5_exported_coverage") + (inputInfo.pixel->QuadSampleMaskPartial() ? " & aps5_covered" : "")) + ";");
    }

    void AlphaCoverage(const std::string& color) {
        const auto& pixel = *inputInfo.pixel;
        if (!pixel.psDitheredAlphaToCoverage) {
            CombineCoverage("aps5_alpha_coverage", "(" + color + ".w >= 0.5f ? 0xffffffffu : 0u)");
            return;
        }
        const auto levels = static_cast<float>(DitheredAlphaMasks(pixel).size());
        const auto last = FloatConstant((levels - 1.0f) / levels);
        const auto positive = "(" + color + ".w > 0.0f ? " + color + ".w : 0.0f)";
        const auto level = "uint((" + positive + " > " + last + " ? " + last + " : " + positive + ") * " + FloatConstant(levels) + ")";
        CombineCoverage("aps5_alpha_coverage", "(aps5_dither[" + level + "] >> ((((uint(aps5_position.x) & 1u) << 1u) | (uint(aps5_position.y) & 1u)) << 3u)) & 0xffu");
    }

    void PixelExport(const IrValue& instruction) {
        const auto& exports = program.Metadata().exportInfo;
        const auto index = instruction.Flags<ExportFlags>().index;
        if (index >= exports.size()) throw std::runtime_error("MSL emitter: an export without export info");
        const auto& exp = exports[index];
        const auto exec = Arg(instruction, 1);
        if (exp.vm) {
            pixelValidMask = true;
            Line("aps5_valid = " + exec + " ? 1u : 0u;");
        }
        if (exp.kind == ExportTargetKind::Null || exp.en == 0u) return;
        if (exp.kind == ExportTargetKind::MrtZ) {
            const auto& pixel = *inputInfo.pixel;
            const auto data = Arg(instruction, 0);
            Line("if (" + exec + ") {");
            ++indent;
            if ((exp.en & 1u) != 0u && writesDepth) {
                const auto depth = "as_type<float>(" + data + ".x)";
                if (std::isinf(pixel.psDepthExportMin) && std::isinf(pixel.psDepthExportMax)) {
                    Line("APS5_STORE_DEPTH(" + depth + ");");
                } else {
                    const auto bound = [](float value) { return "as_type<float>(" + Hex(std::bit_cast<std::uint32_t>(value)) + ")"; };
                    Line("APS5_STORE_DEPTH(precise::fmin(precise::fmax(" + depth + ", " + bound(pixel.psDepthExportMin) + "), " + bound(pixel.psDepthExportMax) + "));");
                }
            }
            if ((exp.en & 2u) != 0u && writesStencil) {
                const auto raw = data + ".y";
                Line("APS5_STORE_STENCIL(" + (pixel.psStencilOperationValueExport ? "((" + raw + " >> 8u) & 0xffu)" : raw) + ");");
            }
            if ((exp.en & 4u) != 0u && pixel.psAlphaToCoverage) {
                if (pixel.psSampleMaskExportEnable) CombineCoverage("aps5_exported_coverage", data + ".z");
            } else if ((exp.en & 4u) != 0u && writesCoverage) {
                Line("aps5_out.coverage = " + HostCoverage(data + ".z" + (pixel.QuadSampleMaskPartial() ? " & aps5_covered" : "")) + ";");
            }
            --indent;
            Line("}");
            return;
        }
        if (exp.kind != ExportTargetKind::Mrt) return;
        const auto output = colorOutputs.find(exp.index);
        if (output == colorOutputs.end()) return;
        if (exp.index >= ColorTargets) throw std::runtime_error("MSL emitter: a color export target exceeds the mapping table");
        const auto mode = TargetOutputMode(exp.index);
        const bool uintOutput = mode == 7u;
        const auto name = "v" + Decimal(Number(instruction)) + "_c";
        const std::string vector = uintOutput ? "uint4" : "float4";
        Line("if (" + exec + ") {");
        ++indent;
        Line("const " + vector + " " + name + "_x = " + ColorExportVector(Arg(instruction, 0), exp, mode, uintOutput) + ";");
        std::array<std::string, 4> mapped;
        for (std::uint32_t component = 0; component < 4u; ++component) {
            const auto id = PipelineSpecialization::ExportBase + exp.index * 4u + component;
            dispatchSpecs.emplace(id, component);
            mapped[component] = name + "_x[" + Spec(id) + "]";
        }
        Line(vector + " " + name + " = " + vector + "(" + mapped[0] + ", " + mapped[1] + ", " + mapped[2] + ", " + mapped[3] + ");");
        if (exp.index == 0u && !uintOutput && inputInfo.pixel->psAlphaToCoverage) AlphaCoverage(name);
        const auto& merges = inputInfo.pixel->merges;
        if (const auto merge = std::ranges::find(merges, exp.index, &TargetMerge::target); merge != merges.end()) {
            if (uintOutput || mode == 5u || mode == 6u) throw std::runtime_error("MSL emitter: a color target merge cannot take an integer or 16-bit normalized export");
            const auto entry = static_cast<std::size_t>(merge - merges.begin());
            storesImages = true;
            if (!merge->blend.enabled && merge->packing != ColorExportPacking::Float11_11_10 && merge->packing != ColorExportPacking::Unorm4_4_4_4) throw std::runtime_error("MSL emitter: a color target merge into an unsupported packing");
            const auto packed = merge->blend.enabled ? std::string() : PackExport(merge->packing == ColorExportPacking::Float11_11_10 ? IrBufferFormat::Format10_11_11Float : IrBufferFormat::Format4_4_4_4UNorm, "aps5_merge" + std::to_string(entry) + "_color");
            Line("{ " + MslMergeExport(*merge, entry, name, packed) + " }");
        }
        if (!uintOutput && mode != 5u && mode != 6u) ExportPacking(name, exp.index, mode);
        const auto location = Decimal(output->second);
        if (output->second == 0u && !uintOutput) {
            const auto reversed = Spec(PipelineSpecialization::ReversedBlend);
            Line("#if " + reversed + " != 0u");
            Line("aps5_out.c0_second = aps5_route(" + name + ", " + reversed + ", " + Decimal(ReversedBlendCode::SecondShift) + "u);");
            Line("aps5_out.c0 = ((" + reversed + " >> " + Decimal(ReversedBlendCode::ColorShift) + "u) & " + Hex(ReversedBlendCode::Routes) + ") == 0u ? " + name + " : aps5_route(" + name + ", " + reversed + ", " + Decimal(ReversedBlendCode::ColorShift) + "u);");
            Line("#else");
            Line("aps5_out.c0 = APS5_COLOR_0(" + name + ");");
            Line("#endif");
        } else {
            Line("aps5_out.c" + location + " = APS5_COLOR_" + location + "(" + name + ");");
        }
        --indent;
        Line("}");
    }

    bool IteratesSamples() const { return inputInfo.pixel->psIteratesSamples; }

    bool ReadsBarycentrics() const { return usesBarycentric || usesLinearBarycentric; }

    std::string RectListWeights() const {
        std::string text = "#ifdef APS5_MSL_RECT_BARYCENTRIC\n    const float3 aps5_rect_weights = float3(1.0f - aps5_in.rect_weight.x - aps5_in.rect_weight.y, aps5_in.rect_weight);\n";
        if (usesBarycentric) text += "    aps5_barycentric = aps5_rect_weights;\n";
        if (usesLinearBarycentric) text += "    aps5_linear_barycentric = aps5_rect_weights;\n";
        return text + "#endif\n";
    }

    bool ReordersSamples() const { return inputInfo.pixel->ReordersSamples() && (readsCoverage || writesCoverage || readsSampleId); }

    std::string GuestCoverage() const {
        const std::string rasterized = std::string("(aps5_coverage & APS5_MSL_SAMPLE_MASK") + (IteratesSamples() ? " & (1u << aps5_sample))" : ")");
        return ReordersSamples() ? "aps5_guest_samples(" + rasterized + ", aps5_order)" : rasterized;
    }

    std::string HostCoverage(const std::string& mask) const {
        return ReordersSamples() ? "aps5_host_samples(" + mask + ", aps5_order)" : mask;
    }

    std::string SampleInputs() const {
        std::string text;
        if (IteratesSamples()) {
            text += "    const float2 aps5_sample_offset = get_sample_position(aps5_sample) - 0.5f;\n";
            if (readsSampleBarycentric && usesLinearBarycentric) {
                text += "    const float3 aps5_sample_barycentric = aps5_linear_barycentric + dfdx(aps5_linear_barycentric) * aps5_sample_offset.x + dfdy(aps5_linear_barycentric) * aps5_sample_offset.y;\n";
            } else if (readsSampleBarycentric) {
                text += "    const float3 aps5_weighted = aps5_barycentric * aps5_position.w;\n";
                text += "    const float3 aps5_weighted_sample = aps5_weighted + dfdx(aps5_weighted) * aps5_sample_offset.x + dfdy(aps5_weighted) * aps5_sample_offset.y;\n";
                text += "    const float3 aps5_sample_barycentric = aps5_weighted_sample / (aps5_position.w + dfdx(aps5_position.w) * aps5_sample_offset.x + dfdy(aps5_position.w) * aps5_sample_offset.y);\n";
            }
            text += "    aps5_position = float4(aps5_position.xy + aps5_sample_offset, aps5_position.zw + dfdx(aps5_position.zw) * aps5_sample_offset.x + dfdy(aps5_position.zw) * aps5_sample_offset.y);\n";
        }
        if (ReordersSamples()) text += "    const uint aps5_order = aps5_orders[(uint(aps5_position.x) & 1u) | ((uint(aps5_position.y) & 1u) << 1u)];\n";
        return text;
    }

    std::string QuadCoverage() const {
        const auto& pixel = *inputInfo.pixel;
        std::string text = "    const uint aps5_quad = (uint(aps5_position.x) & 1u) | ((uint(aps5_position.y) & 1u) << 1u);\n";
        if (pixel.QuadSampleMaskPartial()) {
            const auto row = [&](std::size_t first) { return Hex(static_cast<std::uint32_t>(pixel.quadSampleMask[first]) | (static_cast<std::uint32_t>(pixel.quadSampleMask[first + 1u]) << 16u)); };
            text += "    const uint aps5_covered = (((aps5_quad & 2u) != 0u ? " + row(2u) + " : " + row(0u) + ") >> ((aps5_quad & 1u) << 4u)) & 0xffffu;\n";
            text += "    const bool aps5_uncovered = (" + GuestCoverage() + " & aps5_covered) == 0u;\n";
        } else {
            text += "    const bool aps5_uncovered = ((" + Hex(pixel.quadPixelMask) + " >> aps5_quad) & 1u) == 0u;\n";
        }
        text += "    if (aps5_uncovered) discard_fragment();\n";
        if (pixel.QuadSampleMaskPartial()) text += "    aps5_out.coverage = " + HostCoverage("aps5_covered") + ";\n";
        return text;
    }

    bool DeclaresEarlyTests() const { return !inputInfo.pixel->merges.empty() || (inputInfo.pixel->psEarlyZ && !inputInfo.pixel->psAlphaToCoverage && !inputInfo.pixel->QuadMasked()); }

    void PrepareMerges() {
        const auto& images = program.Info().images;
        const auto first = static_cast<std::size_t>(std::ranges::find_if(images, &ImageResource::targetMerge) - images.begin());
        const auto& descriptors = program.Metadata().bindings.descriptors;
        for (std::size_t entry = 0; entry < inputInfo.pixel->merges.size(); ++entry) {
            const auto resource = static_cast<std::uint32_t>(first + entry);
            const auto& image = images.at(resource);
            if (inputInfo.pixel->merges[entry].layered) dispatchSpecs.emplace(PipelineSpecialization::MeshLayerBase, 0u);
            if (!image.targetMerge) throw std::runtime_error("MSL emitter: a color target merge image was not collected");
            (void)Texture(image, resource);
            const auto kind = DescriptorBindingForImage(image);
            const auto group = std::ranges::find(descriptors, kind, [](const auto& descriptor) { return descriptor.kind; });
            const auto element = static_cast<std::uint32_t>(std::ranges::find(group->resources, resource) - group->resources.begin());
            mergeTextures.push_back({"APS5_SLOT_0_" + Decimal(BindingNumber(kind)) + " + " + (target.argumentTable ? Decimal(element) + "u" : Spec(PipelineSpecialization::DescriptorIndex(static_cast<std::uint32_t>(kind), element))), TextureType(image)});
        }
        usesPosition = true;
    }

    void PreparePixel() {
        if (inputInfo.pixel == nullptr) throw std::runtime_error("MSL emitter: pixel input info is missing");
        const auto& pixel = *inputInfo.pixel;
        const auto& metadata = program.Metadata();
        if (!pixel.merges.empty()) {
            if (pixel.mergeSamples > 1u) throw MslNotYet("multisampled color target merge");
            const auto exports = [&](StageOutputKind kind) { return std::ranges::any_of(program.Info().outputs, [&](const auto& output) { return output.kind == kind; }); };
            CheckMslTargetMerges(pixel, exports(StageOutputKind::Depth), exports(StageOutputKind::StencilRef), WritesResources(false), std::ranges::find(target.supportedCapabilities, DeviceFeature::FragmentShaderPixelInterlock) != target.supportedCapabilities.end());
            PrepareMerges();
        }
        if (pixel.psOrderedPixelShader) throw MslNotYet("ordered pixel shader");
        readsSampleId = pixel.psIteratesSamples;
        if (pixel.QuadMasked() || (pixel.psAlphaToCoverage && pixel.psDitheredAlphaToCoverage)) usesPosition = true;
        if (pixel.psAlphaToCoverage) writesCoverage = true;
        if (pixel.QuadSampleMaskPartial()) {
            readsCoverage = true;
            writesCoverage = true;
        }
        for (const auto& input : program.Info().inputs) {
            switch (input.kind) {
            case StageInputKind::Parameter: {
                if (input.perVertex) throw MslNotYet("per-vertex pixel input");
                if (input.location >= 32u || input.location >= pixel.inputNum) throw std::runtime_error("MSL emitter: pixel interpolator index is out of range");
                if (pixel.InputIsFp16(input.location)) throw MslNotYet("16-bit pixel input");
                if (pixel.InputIsDefault(input.location)) break;
                const auto slot = pixel.InputSlot(input.location);
                const bool flat = pixel.InputIsFlat(input.location) || (metadata.pixelFirstVertexInputs >> input.location & 1u) != 0u;
                const bool linear = !flat && pixel.InputIsLinear(input.location, metadata.pixelLinearInputs, metadata.pixelPerspectiveInputs);
                const std::string qualifier = flat ? "flat" : std::string(pixel.psIteratesSamples && (metadata.pixelCenterInputs >> input.location & 1u) == 0u ? "sample_" : "center_") + (linear ? "no_perspective" : "perspective");
                const auto [found, inserted] = pixelInputs.emplace(slot, qualifier);
                if (!inserted && found->second != qualifier) throw MslNotYet("pixel inputs sharing a location disagree on interpolation");
                parameterSlots[input.location] = slot;
                break;
            }
            case StageInputKind::FragCoord: usesPosition = true; break;
            case StageInputKind::FrontFacing: usesFrontFacing = true; break;
            case StageInputKind::HelperInvocation: readsHelper = true; break;
            case StageInputKind::Layer: usesLayerInput = true; break;
            case StageInputKind::SampleMask: readsCoverage = true; break;
            case StageInputKind::SampleId: readsSampleId = true; break;
            case StageInputKind::RasterPrimitive:
            case StageInputKind::LayerExported: break;
            case StageInputKind::BaryCoordSmooth:
            case StageInputKind::BaryCoordNoPerspective:
                if (metadata.barycentricEmulation) throw MslNotYet("emulated barycentrics");
                if (input.kind == StageInputKind::BaryCoordNoPerspective) {
                    usesLinearBarycentric = true;
                } else {
                    usesBarycentric = true;
                    usesPosition |= metadata.barycentricBuiltinsUnnormalized;
                }
                break;
            default: throw MslNotYet("pixel input " + Decimal(static_cast<std::uint32_t>(input.kind)));
            }
        }
        for (const auto& output : program.Info().outputs) {
            if (output.kind == StageOutputKind::Depth) {
                writesDepth = true;
                continue;
            }
            if (output.kind == StageOutputKind::StencilRef) {
                writesStencil = true;
                continue;
            }
            if (output.kind == StageOutputKind::SampleMask) {
                writesCoverage = true;
                continue;
            }
            if (output.kind != StageOutputKind::Mrt) throw MslNotYet("pixel output " + Decimal(static_cast<std::uint32_t>(output.kind)));
            if (output.index >= ColorTargets) throw std::runtime_error("MSL emitter: a color output beyond the eight targets");
            colorOutputs[output.index] = output.location;
        }
        if (pixel.psIteratesSamples || ReordersSamples()) usesPosition = true;
        for (const auto& [index, location] : colorOutputs) dispatchSpecs.emplace(PipelineSpecialization::ExportPackingBase + index, static_cast<std::uint32_t>(ColorExportPacking::None));
        dispatchSpecs.emplace(PipelineSpecialization::DualSourceBlend, 0u);
        dispatchSpecs.emplace(PipelineSpecialization::ReversedBlend, 0u);
    }

    std::string PixelInterface() const {
        std::string text;
        if (inputInfo.pixel->psAlphaToCoverage && inputInfo.pixel->psDitheredAlphaToCoverage) {
            const auto masks = DitheredAlphaMasks(*inputInfo.pixel);
            text += "constant uint aps5_dither[" + Decimal(static_cast<std::uint32_t>(masks.size())) + "] = {";
            for (std::size_t i = 0; i < masks.size(); ++i) text += (i == 0u ? "" : ", ") + Hex(masks[i]);
            text += "};\n";
        }
        if (!pixelInputs.empty() || ReadsBarycentrics()) {
            text += "struct aps5_pixel_in {\n";
            for (const auto& [slot, qualifier] : pixelInputs) text += "    float4 p" + Decimal(slot) + " [[user(locn" + Decimal(slot) + "), " + qualifier + "]];\n";
            if (ReadsBarycentrics()) text += "#ifdef APS5_MSL_RECT_BARYCENTRIC\n    float2 rect_weight [[user(aps5_rect_weight), center_no_perspective]];\n#endif\n";
            text += "};\n";
        }
        const auto dual = Spec(PipelineSpecialization::DualSourceBlend);
        const auto reversed = Spec(PipelineSpecialization::ReversedBlend);
        if (ReordersSamples()) {
            text += "constant uint aps5_orders[4] = {";
            for (std::size_t pixel = 0; pixel < 4u; ++pixel) {
                const auto order = inputInfo.pixel->sampleOrder[pixel];
                text += (pixel == 0u ? "" : ", ") + Hex(order == 0u ? 0x76543210u : order);
            }
            text += "};\n";
            text += "static inline uint aps5_guest_samples(uint bits, uint order) {\n    uint guest = bits & 0xffffff00u;\n    for (uint index = 0u; index < 8u; ++index) guest |= ((bits >> index) & 1u) << ((order >> (index << 2u)) & 7u);\n    return guest;\n}\n";
            text += "static inline uint aps5_host_samples(uint bits, uint order) {\n    uint host = bits & 0xffffff00u;\n    for (uint index = 0u; index < 8u; ++index) host |= ((bits >> ((order >> (index << 2u)) & 7u)) & 1u) << index;\n    return host;\n}\n";
        }
        if (!IteratesSamples()) text += "#if defined(APS5_MSL_SAMPLE_RATE) && APS5_MSL_SAMPLE_RATE\n#error a pixel function written to run once per pixel cannot run per sample\n#endif\n";
        text += "#ifndef APS5_MSL_SAMPLE_MASK\n#define APS5_MSL_SAMPLE_MASK 0xffffffffu\n#endif\n";
        text += "#ifndef APS5_MSL_EARLY_TESTS\n#define APS5_MSL_EARLY_TESTS 0\n#endif\n#ifndef APS5_MSL_DEPTH16\n#define APS5_MSL_DEPTH16 0\n#endif\n#if APS5_MSL_EARLY_TESTS && APS5_MSL_DEPTH16\n#error early fragment tests cannot be combined with a depth rounded in the pixel function\n#endif\n";
        text += std::string("#if ") + (DeclaresEarlyTests() ? "!APS5_MSL_DEPTH16" : "APS5_MSL_EARLY_TESTS") + "\n#define APS5_EARLY_TESTS 1\n#define APS5_STORE_DEPTH(value)\n#define APS5_STORE_STENCIL(value)\n#else\n#define APS5_EARLY_TESTS 0\n#define APS5_STORE_DEPTH(value) aps5_out.depth = value\n#define APS5_STORE_STENCIL(value) aps5_out.stencil = value\n#endif\n";
        text += "struct aps5_pixel_out {\n";
        for (const auto& [index, location] : colorOutputs) {
            const auto packing = Spec(PipelineSpecialization::ExportPackingBase + index);
            const bool uintOutput = TargetOutputMode(index) == 7u;
            const auto suffix = Decimal(location);
            std::string attribute = "[[color(" + suffix + ")]]";
            if (location == 1u) {
                text += "#if " + dual + " != 0u\n#define APS5_COLOR_ATTRIBUTE_1 [[color(0), index(1)]]\n#else\n#define APS5_COLOR_ATTRIBUTE_1 [[color(1)]]\n#endif\n";
                attribute = "APS5_COLOR_ATTRIBUTE_1";
            }
            if (uintOutput) {
                text += "#if " + packing + " != 0u\n#error a packed fragment output must be a float4\n#endif\n";
                text += "    uint4 c" + suffix + " " + attribute + ";\n";
                text += "#define APS5_COLOR_" + suffix + "(value) (value)\n";
                if (location == 0u) text += "#if " + reversed + " != 0u\n#error reversed-order blending needs a float4 MRT0 output\n#endif\n";
                continue;
            }
            text += "#if " + packing + " != 0u\n";
            if (location == 1u) text += "#if " + dual + " != 0u\n#error the second dual-source blend color cannot be packed\n#endif\n";
            if (location == 0u) text += "#if " + reversed + " != 0u\n#error reversed-order blending needs a float4 MRT0 output\n#endif\n";
            text += "    uint4 c" + suffix + " " + attribute + ";\n#define APS5_COLOR_" + suffix + "(value) as_type<uint4>(value)\n#else\n";
            text += "    float4 c" + suffix + " " + attribute + ";\n#define APS5_COLOR_" + suffix + "(value) (value)\n#endif\n";
        }
        if (colorOutputs.contains(0u) && TargetOutputMode(0u) != 7u) {
            text += "#if " + reversed + " != 0u\n";
            if (colorOutputs.size() != 1u) text += "#error reversed-order blending needs MRT0 to be the only color output\n";
            text += "#if " + dual + " != 0u\n#error reversed-order blending cannot be combined with dual-source blending\n#endif\n";
            text += "    float4 c0_second [[color(0), index(1)]];\n#endif\n";
        }
        text += "#if APS5_MSL_DEPTH16\n    float depth [[depth(any)]];\n";
        if (writesDepth) {
            const auto conservative = inputInfo.pixel->psConservativeZExport;
            text += std::string("#elif !APS5_EARLY_TESTS\n    float depth [[depth(") + (conservative == ConservativeZExport::LessThanZ ? "less" : conservative == ConservativeZExport::GreaterThanZ ? "greater" : "any") + ")]];\n";
        }
        text += "#endif\n";
        if (writesStencil) text += "#if !APS5_EARLY_TESTS\n    uint stencil [[stencil]];\n#endif\n";
        text += writesCoverage ? "    uint coverage [[sample_mask]];\n" : "#if APS5_MSL_SAMPLE_MASK != 0xffffffffu\n    uint coverage [[sample_mask]];\n#endif\n";
        text += "};\n";
        text += std::string("#if APS5_MSL_SAMPLE_MASK != 0xffffffffu\n#define APS5_COVERAGE_FINISH aps5_out.coverage ") + (writesCoverage ? "&=" : "=") + " APS5_MSL_SAMPLE_MASK;\n#else\n#define APS5_COVERAGE_FINISH\n#endif\n";
        text += "static inline float4 aps5_route(float4 value, uint code, uint shift) {\n    float4 routed;\n    for (uint component = 0u; component < 4u; ++component) {\n        const uint route = (code >> (shift + " + Decimal(ReversedBlendCode::RouteBits) + "u * component)) & " + Hex(ReversedBlendCode::RouteMask) + ";\n        routed[component] = route == " + Hex(ReversedBlendCode::Own) + " ? value[component] : route == " + Hex(ReversedBlendCode::Component0) + " ? value[0] : route == " + Hex(ReversedBlendCode::Zero) + " ? 0.0f : 1.0f;\n    }\n    return routed;\n}\n";
        text += "static inline uint aps5_widened_half(uint bits) {\n    const uint sign = (bits & 0x8000u) << 16u;\n    const uint exponent = (bits >> 10u) & 0x1fu;\n    const uint mantissa = bits & 0x3ffu;\n    const uint fraction = mantissa << 13u;\n    const uint finite = ((exponent + 112u) << 23u) | fraction;\n    const uint infinite = 0x7f800000u | fraction | (mantissa == 0u ? 0u : 0x400000u);\n    const uint msb = 31u - clz(mantissa | 1u);\n    const uint subnormal = ((msb + 103u) << 23u) | ((mantissa << (23u - msb)) & 0x7fffffu);\n    const uint tiny = mantissa == 0u ? 0u : subnormal;\n    return sign | (exponent == 0u ? tiny : (exponent == 0x1fu ? infinite : finite));\n}\n";
        text += "#if APS5_MSL_DEPTH16\n#define APS5_DEPTH_FINISH aps5_out.depth = rint(precise::clamp(aps5_out.depth, 0.0f, 1.0f) * 65535.0f) * as_type<float>(0x37800080u);\n#else\n#define APS5_DEPTH_FINISH\n#endif\n";
        std::string keep = "aps5_valid != 0u";
        if (readsHelper) keep += " || aps5_helper";
        const std::string kill = pixelValidMask ? "if (!(" + keep + ")) discard_fragment(); " : std::string();
        const std::string stop = masksWrites ? "if (" + Faulted(0u) + ") { discard_fragment(); return aps5_out; } " : std::string();
        if (!mergeTextures.empty()) text += MslMergeArguments(mergeTextures);
        text += "#define APS5_PIXEL_RETURN { " + stop + MslMergeFlush(*inputInfo.pixel, pixelValidMask) + kill + "APS5_DEPTH_FINISH APS5_COVERAGE_FINISH return aps5_out; }\n";
        return text;
    }

    void Export(const IrValue& instruction) {
        if (pixelStage) return PixelExport(instruction);
        if (!vertexStage && !meshStage) throw MslNotYet("opcode SetAttribute");
        const auto& exports = program.Metadata().exportInfo;
        const auto index = instruction.Flags<ExportFlags>().index;
        if (index >= exports.size()) throw std::runtime_error("MSL emitter: an export without export info");
        const auto& exp = exports[index];
        if (exp.kind == ExportTargetKind::Null || exp.en == 0u) return;
        const auto data = Arg(instruction, 0);
        const auto name = "v" + Decimal(Number(instruction)) + "_e";
        Line("if (" + Arg(instruction, 1) + ") {");
        ++indent;
        if (exp.kind == ExportTargetKind::Position && exp.index != 0u) {
            AuxPositionExport(data, exp);
        } else if (exp.kind == ExportTargetKind::Position) {
            PositionExport(name, data, exp);
        } else if (meshStage && exp.kind == ExportTargetKind::Primitive) {
            Line(ExportMember("primitive") + " = " + data + ".x;");
        } else if (exp.kind != ExportTargetKind::Primitive && exp.kind != ExportTargetKind::Mrt && exp.kind != ExportTargetKind::MrtZ) {
            const auto output = parameterOutputs.find(exp.index);
            if (output != parameterOutputs.end()) Line(ExportMember("p" + Decimal(output->second)) + " = " + ExportVector(data, exp) + ";");
        }
        --indent;
        Line("}");
    }

    std::string VertexInterface() const {
        std::string text;
        if (!vertexAttributes.empty()) {
            text += "struct aps5_vertex_in {\n";
            for (const auto& [location, attribute] : vertexAttributes) {
                const std::string scalar = attribute.numeric == IrTextureNumericClass::Uint ? "uint" : attribute.numeric == IrTextureNumericClass::Sint ? "int" : "float";
                const auto member = (attribute.components > 1u ? Decimal(attribute.components) : std::string()) + " a" + Decimal(location) + " [[attribute(" + Decimal(location) + ")]];\n";
                if (!preparedAttributes.contains(location)) {
                    text += "    " + scalar + member;
                    continue;
                }
                const auto kind = Spec(PipelineSpecialization::VertexBase + location * PipelineSpecialization::VertexWords + 5u);
                text += "#if " + kind + " == 1u\n    int" + member + "#elif " + kind + " == 2u\n    uint" + member + "#else\n    float" + member + "#endif\n";
            }
            text += "};\n";
        }
        text += "#ifndef APS5_MSL_POINTS\n#define APS5_MSL_POINTS 0\n#endif\n#ifndef APS5_MSL_CLIP_NEGATIVE_ONE_TO_ONE\n#define APS5_MSL_CLIP_NEGATIVE_ONE_TO_ONE 0\n#endif\n#ifndef APS5_MSL_RASTERIZATION_DISABLED\n#define APS5_MSL_RASTERIZATION_DISABLED 0\n#endif\n";
        text += "struct aps5_vertex_out {\n    float4 position [[position, invariant]];\n";
        if (writesPointSize) {
            text += "#if APS5_MSL_POINTS\n    float point_size [[point_size]];\n#else\n    float point_size;\n#endif\n";
        } else {
            text += "#if APS5_MSL_POINTS\n    float point_size [[point_size]];\n#endif\n";
        }
        if (clipDistances != 0u) text += "    float clip [[clip_distance]] [" + Decimal(clipDistances) + "];\n";
        if (writesLayer) text += "    uint layer [[render_target_array_index]];\n";
        if (writesViewport) text += "    uint viewport [[viewport_array_index]];\n";
        std::set<std::uint32_t> locations;
        for (const auto& [index, location] : parameterOutputs) locations.insert(location);
        for (const auto location : locations) text += "    float4 p" + Decimal(location) + " [[user(locn" + Decimal(location) + ")]];\n";
        if (ExpandsRectLists()) text += "#ifdef APS5_MSL_RECT_BARYCENTRIC\n    float2 rect_weight [[user(aps5_rect_weight)]];\n#endif\n";
        text += "};\n";
        text += "static inline aps5_vertex_out aps5_vertex_finish(aps5_vertex_out out) {\n#if APS5_MSL_CLIP_NEGATIVE_ONE_TO_ONE\n    out.position.z = (out.position.z + out.position.w) * 0.5f;\n#endif\n    out.position.y = -(out.position.y);\n    return out;\n}\n";
        text += "#ifndef APS5_MSL_RECT_LIST\n#define APS5_MSL_RECT_LIST 0\n#endif\n";
        if (!ExpandsRectLists()) text += "#if APS5_MSL_RECT_LIST\n#error this vertex function cannot expand rect lists\n#endif\n";
        text += "#if APS5_MSL_RASTERIZATION_DISABLED\n#define APS5_VERTEX_RESULT vertex void\n#else\n#define APS5_VERTEX_RESULT vertex aps5_vertex_out\n#endif\n";
        text += "#if APS5_MSL_RECT_LIST\n#define APS5_VERTEX_RETURN return aps5_out\n#elif APS5_MSL_RASTERIZATION_DISABLED\n#define APS5_VERTEX_RETURN return\n#else\n#define APS5_VERTEX_RETURN return aps5_vertex_finish(aps5_out)\n#endif\n";
        return text;
    }

    std::string Definitions() const {
        std::string text;
        for (const auto& [id, value] : dispatchSpecs) {
            text += "#ifndef " + Spec(id) + "\n#define " + Spec(id) + " " + Hex(value) + "\n#endif\n";
        }
        if (deviceLds && !target.argumentTable) text += "struct aps5_lds_slots {\n    device uint* memory [[id(0)]];\n};\n";
        if (splitState && !target.argumentTable) text += "struct aps5_split_slots {\n    device uint* state [[id(0)]];\n};\n";
        if (!usesSet) return text + "\n";
        if (target.argumentTable) return text + TableDefinitions();
        std::string slots = "1u";
        for (const auto& [binding, last] : usedBindings) {
            const auto suffix = "0_" + Decimal(binding);
            text += "#ifdef APS5_SLOT_" + suffix + "\n";
            std::string end = Hex(last + 1u);
            if (const auto elements = heapElements.find(binding); elements != heapElements.end()) {
                for (const auto index : elements->second) end = "aps5_max(" + end + ", " + Spec(index) + " + 1u)";
            }
            text += "#define APS5_END_" + suffix + " (APS5_SLOT_" + suffix + " + " + end + ")\n";
            text += "#define APS5_BUFFER_" + suffix + "(element) (aps5_set0.slot[APS5_SLOT_" + suffix + " + (element)])\n";
            text += "#define APS5_BUFFER_BYTES_" + suffix + "(element) (aps5_set0.slot[APS5_SIZE_SLOT_0][APS5_SLOT_" + suffix + " + (element)])\n";
            text += "#define APS5_IMAGE_" + suffix + "(element) (reinterpret_cast<constant aps5_image_" + suffix + "*>(&aps5_set0.slot[APS5_SLOT_" + suffix + " + (element)])->t)\n";
            text += "#define APS5_TABLE_" + suffix + "(type, element) (reinterpret_cast<constant type*>(&aps5_set0.slot[APS5_SLOT_" + suffix + "])[(element)].t)\n";
            text += "#elif defined(APS5_MSL_GUARD_SLOTS)\n";
            text += "[[gnu::const]] constant uchar* aps5_missing_slot_" + suffix + "(uint element);\n[[gnu::const]] device uint* aps5_missing_slot_" + suffix + "_buffer(uint element);\n[[gnu::const]] uint aps5_missing_slot_" + suffix + "_bytes(uint element);\n";
            text += "#define APS5_TABLE_" + suffix + "(type, element) (reinterpret_cast<constant type*>(aps5_missing_slot_" + suffix + "(uint(element)))->t)\n";
            text += "#define APS5_END_" + suffix + " 0u\n";
            text += "#define APS5_IMAGE_" + suffix + "(element) (reinterpret_cast<constant aps5_image_" + suffix + "*>(aps5_missing_slot_" + suffix + "(uint(element)))->t)\n";
            text += "#define APS5_BUFFER_" + suffix + "(element) (aps5_missing_slot_" + suffix + "_buffer(uint(element)))\n";
            text += "#define APS5_BUFFER_BYTES_" + suffix + "(element) (aps5_missing_slot_" + suffix + "_bytes(uint(element)))\n";
            text += "#else\n";
            text += "#define APS5_TABLE_" + suffix + "(type, element) (reinterpret_cast<constant type*>(&aps5_set0.slot[0])->t)\n";
            text += "#define APS5_END_" + suffix + " 0u\n";
            text += "#define APS5_IMAGE_" + suffix + "(element) (reinterpret_cast<constant aps5_image_" + suffix + "*>(&aps5_set0.slot[0])->t)\n";
            text += "#define APS5_BUFFER_" + suffix + "(element) (static_cast<device uint*>(nullptr))\n";
            text += "#define APS5_BUFFER_BYTES_" + suffix + "(element) 0u\n";
            text += "#endif\n";
            slots = "aps5_max(" + slots + ", APS5_END_" + suffix + ")";
        }
        text += "#ifdef APS5_SIZE_SLOT_0\n#define APS5_END_SIZES_0 (APS5_SIZE_SLOT_0 + 1u)\n#else\n#define APS5_END_SIZES_0 0u\n#endif\n";
        text += "constexpr uint aps5_max(uint a, uint b) { return a > b ? a : b; }\n";
        for (const auto& [number, type] : imageKinds) text += "struct aps5_image_0_" + Decimal(number) + " {\n    " + type + " t [[id(0)]];\n};\n";
        text += "struct aps5_set0_slots {\n    device uint* slot [[id(0)]] [aps5_max(" + slots + ", APS5_END_SIZES_0)];\n};\n";
        return text + "\n";
    }

    enum class ParameterUse { Entry, GuestVertex, GuestCall, RectListEntry };

    bool ExpandsRectLists() const {
        return RectListRefusal() == MslRectListRefusal::Unrecorded;
    }

    MslRectListRefusal RectListRefusal() const {
        if (!vertexStage || tess.stage != MslTessellation::Stage::None) return MslRectListRefusal::NotVertex;
        if (writesLayer) return MslRectListRefusal::Layer;
        if (writesViewport) return MslRectListRefusal::ViewportIndex;
        if (WritesResources()) return MslRectListRefusal::Resources;
        return MslRectListRefusal::Unrecorded;
    }

    std::string PulledAttributes() const {
        std::string text(VertexFetch);
        std::string parameters = "uint aps5_vertex, uint aps5_instance";
        std::string fetches;
        for (const auto& [location, attribute] : vertexAttributes) {
            const auto name = "APS5_MSL_ATTRIBUTE_" + Decimal(location);
            text += "#ifndef " + name + "_FETCH\n#error a rect list needs the layout of vertex attribute " + Decimal(location) + "\n#endif\n";
            parameters += ", device const uchar* aps5_attribute_" + Decimal(location);
            fetches += "    aps5_attribute(aps5_in.a" + Decimal(location) + ", " + name + "_FETCH(aps5_attribute_" + Decimal(location) + " + " + name + "_OFFSET + ulong(" + name + "_STRIDE) * (" + name + "_PER_INSTANCE != 0u ? aps5_instance : aps5_vertex)));\n";
        }
        text += "static inline aps5_vertex_in aps5_pull_attributes(" + parameters + ")\n{\n    aps5_vertex_in aps5_in;\n" + fetches + "    return aps5_in;\n}\n";
        return text;
    }

    std::string RectListEntry() const {
        const auto fault = Decimal(BindingNumber(RuntimeAbi::Binding::FaultBuffer));
        const auto word = [](std::size_t offset) { return Decimal(static_cast<std::uint32_t>(offset / sizeof(std::uint32_t))) + "u"; };
        std::string text = "#if APS5_MSL_RECT_LIST\n";
        if (target.argumentTable && !usedBindings.contains(BindingNumber(RuntimeAbi::Binding::FaultBuffer))) text += "#define APS5_SLOT_0_" + fault + " " + Decimal(ArgumentTableAbi::HeadOffset(ArgumentTableAbi::Head::FaultBuffer) / ArgumentTableAbi::SlotBytes) + "u\n";
        text += "#ifndef APS5_SLOT_0_" + fault + "\n#error a rect list needs the fault buffer in its vertex stage\n#endif\n";
        text += "#if !defined(APS5_MSL_RECT_FLAT) || !defined(APS5_MSL_RECT_FLAT_VERTEX)\n#error a rect list needs the flat parameters of its pixel stage\n#endif\n";
        text += "#ifndef APS5_MSL_RECT_DRAW_BUFFER\n#error a rect list needs the buffer that describes its draw\n#endif\n";
        text += "struct aps5_rect_draw {\n    device const uchar* indices;\n    uint base;\n    uint first;\n    uint limit;\n    uint bytes;\n};\n";
        text += "static inline uint aps5_rect_guest(constant aps5_rect_draw& draw, uint base, uint number)\n{\n";
        text += "    if (draw.bytes == 0u) return base + number;\n";
        text += "    const uint at = draw.first + number;\n";
        text += "    if (at < number || at >= draw.limit) return draw.base;\n";
        text += "    return draw.base + (draw.bytes == 2u ? uint(reinterpret_cast<device const ushort*>(draw.indices)[at]) : reinterpret_cast<device const uint*>(draw.indices)[at]);\n}\n";
        text += "struct aps5_rect_slots {\n    device uint* slot [[id(0)]] [APS5_SLOT_0_" + fault + " + 1u];\n};\n";
        text += "static inline void aps5_rect_fault(device uint* fault)\n{\n";
        text += "    const uint previous = atomic_fetch_or_explicit(reinterpret_cast<device atomic_uint*>(fault + " + word(offsetof(BdaAbi::Fault, claim)) + "), " + Decimal(BdaAbi::FaultClaimed | BdaAbi::FaultClaimOtherFaults) + "u, memory_order_relaxed);\n";
        text += "    if ((previous & " + Decimal(BdaAbi::FaultClaimed) + "u) != 0u) return;\n";
        text += "    fault[1] = " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultReason::InvalidRectangle)) + "u;\n";
        text += "    for (uint index = 2u; index < 7u; ++index) fault[index] = 0u;\n";
        text += "    fault[0] = " + Decimal(static_cast<std::uint32_t>(BdaAbi::FaultState::Ready)) + "u;\n}\n";
        text += RectangleVertex;
        if (!vertexAttributes.empty()) text += PulledAttributes();
        std::string fourth;
        std::string flat;
        if (clipDistances != 0u) fourth += "        for (uint plane = 0u; plane < " + Decimal(clipDistances) + "u; ++plane) aps5_out.clip[plane] = aps5_rect_mix(aps5_v[0].clip[plane], aps5_v[1].clip[plane], aps5_v[2].clip[plane], aps5_r.weight);\n";
        std::set<std::uint32_t> locations;
        for (const auto& [index, location] : parameterOutputs) locations.insert(location);
        for (const auto location : locations) {
            const auto member = ".p" + Decimal(location);
            fourth += "        aps5_out" + member + " = aps5_rect_mix(aps5_v[0]" + member + ", aps5_v[1]" + member + ", aps5_v[2]" + member + ", aps5_r.weight);\n";
            flat += "    if (((APS5_MSL_RECT_FLAT >> " + Decimal(location) + "u) & 1u) != 0u) aps5_out" + member + " = aps5_v[APS5_MSL_RECT_FLAT_VERTEX]" + member + ";\n";
        }
        text += "APS5_VERTEX_RESULT main0(" + Parameters(ParameterUse::RectListEntry) + ")\n{\n";
        text += "    const uint aps5_host = aps5_vertex_id - aps5_base_vertex;\n";
        text += "    aps5_vertex_out aps5_v[3];\n";
        text += "    for (uint aps5_i = 0u; aps5_i < 3u; ++aps5_i) {\n        const uint aps5_guest = aps5_rect_guest(aps5_rect_list, aps5_base_vertex, aps5_host / 6u * 3u + aps5_i);\n        aps5_v[aps5_i] = aps5_guest_vertex(" + Parameters(ParameterUse::GuestCall) + ");\n    }\n";
        text += "    const aps5_rect aps5_r = aps5_rectangle(aps5_v[0].position, aps5_v[1].position, aps5_v[2].position);\n";
        text += "    if (!aps5_r.valid && !aps5_r.empty) aps5_rect_fault(reinterpret_cast<constant aps5_rect_slots&>(aps5_set0).slot[APS5_SLOT_0_" + fault + "]);\n";
        text += "#if APS5_MSL_RASTERIZATION_DISABLED\n    return;\n#else\n";
        text += "    const uint aps5_corner = aps5_rect_corners[aps5_host % 6u];\n";
        text += "    aps5_vertex_out aps5_out = aps5_v[(aps5_r.corner + aps5_corner) % 3u];\n";
        text += "    if (aps5_corner == 3u) {\n        aps5_out.position = aps5_r.fourth;\n" + fourth + "    }\n" + flat;
        text += "#ifdef APS5_MSL_RECT_BARYCENTRIC\n    const uint aps5_from = (aps5_r.corner + aps5_corner) % 3u;\n    aps5_out.rect_weight = aps5_corner == 3u ? aps5_r.weight.yz : float2(aps5_from == 1u ? 1.0f : 0.0f, aps5_from == 2u ? 1.0f : 0.0f);\n#endif\n";
        text += "    if (aps5_r.empty || !aps5_r.valid) aps5_out.position = float4(2.0f, 2.0f, 0.0f, 1.0f);\n";
        text += "    return aps5_vertex_finish(aps5_out);\n#endif\n}\n#endif\n";
        return text;
    }

    std::string Parameters(ParameterUse use = ParameterUse::Entry) const {
        std::vector<std::string> parameters = MslTessellation::Parameters(tess);
        if (vertexStage && !vertexAttributes.empty() && use != ParameterUse::RectListEntry) parameters.push_back("aps5_vertex_in aps5_in [[stage_in]]");
        if (use == ParameterUse::RectListEntry) {
            for (const auto& [location, attribute] : vertexAttributes) parameters.push_back("device const uchar* aps5_attribute_" + Decimal(location) + " [[buffer(APS5_MSL_ATTRIBUTE_" + Decimal(location) + "_BUFFER)]]");
        }
        if (pixelStage && !pixelInputs.empty()) parameters.push_back("aps5_pixel_in aps5_in [[stage_in]]");
        if (usesPosition) parameters.push_back("float4 aps5_position [[position]]");
        if (usesFrontFacing) parameters.push_back("bool aps5_front_facing [[front_facing]]");
        if (readsCoverage) parameters.push_back("uint aps5_coverage [[sample_mask]]");
        if (readsSampleId) parameters.push_back("uint aps5_sample [[sample_id]]");
        if (usesLayerInput) parameters.push_back("uint aps5_layer [[render_target_array_index]]");
        if (usesBarycentric) parameters.push_back("float3 aps5_barycentric [[barycentric_coord, center_perspective]]");
        if (usesLinearBarycentric) parameters.push_back("float3 aps5_linear_barycentric [[barycentric_coord, center_no_perspective]]");
        if (use == ParameterUse::RectListEntry) parameters.push_back("constant aps5_rect_draw& aps5_rect_list [[buffer(APS5_MSL_RECT_DRAW_BUFFER)]]");
        if (use == ParameterUse::RectListEntry) parameters.push_back("uint aps5_base_vertex [[base_vertex]]");
        if (usesVertexId || use == ParameterUse::RectListEntry) parameters.push_back("uint aps5_vertex_id [[vertex_id]]");
        if (usesInstanceId || (use == ParameterUse::RectListEntry && !vertexAttributes.empty())) parameters.push_back("uint aps5_instance_id [[instance_id]]");
        if (usesBaseInstance) parameters.push_back("uint aps5_base_instance [[base_instance]]");
        if (!usesSet && use == ParameterUse::RectListEntry) parameters.push_back("constant aps5_rect_slots& aps5_set0 [[buffer(" + Decimal(RuntimeAbi::DescriptorSet) + ")]]");
        if (usesSet) parameters.push_back(std::string(mergeTextures.empty() ? "constant aps5_set0_slots& aps5_set0" : "constant aps5_merge_slots& aps5_merges") + " [[buffer(" + Decimal(RuntimeAbi::DescriptorSet) + ")]]");
        if (deviceLds && !target.argumentTable) parameters.push_back("constant aps5_lds_slots& aps5_set1 [[buffer(" + Decimal(WorkgroupMemoryDescriptorSet) + ")]]");
        if (deviceLds) parameters.push_back("uint3 aps5_groups [[threadgroups_per_grid]]");
        if (splitState && !target.argumentTable) parameters.push_back("constant aps5_split_slots& aps5_set3 [[buffer(" + Decimal(SplitStateAbi::DescriptorSet) + ")]]");
        if (usesPush) parameters.push_back("constant uint* aps5_push [[buffer(8)]]");
        if (usesGroup) parameters.push_back("uint3 aps5_group [[threadgroup_position_in_grid]]");
        if (usesLocal) parameters.push_back("uint3 aps5_local [[thread_position_in_threadgroup]]");
        if (usesIndex) parameters.push_back("uint aps5_index [[thread_index_in_threadgroup]]");
        if (usesGlobal) parameters.push_back("uint3 aps5_global [[thread_position_in_grid]]");
        if (usesLane) parameters.push_back("uint aps5_lane [[thread_index_in_simdgroup]]");
        if (usesOrigin) parameters.push_back("uint3 aps5_origin [[grid_origin]]");
        if (use == ParameterUse::GuestVertex || use == ParameterUse::GuestCall) {
            for (auto& parameter : parameters) {
                parameter.resize(parameter.find(" [["));
                if (use == ParameterUse::GuestCall) parameter.erase(0, parameter.rfind(' ') + 1u);
                if (parameter == "aps5_vertex_id") parameter = "aps5_guest";
                if (use == ParameterUse::GuestCall && parameter == "aps5_in") {
                    parameter = "aps5_pull_attributes(aps5_guest, aps5_instance_id";
                    for (const auto& [location, attribute] : vertexAttributes) parameter += ", aps5_attribute_" + Decimal(location);
                    parameter += ")";
                }
            }
        }
        std::string text;
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            if (index != 0) text += ", ";
            text += parameters[index];
        }
        return text;
    }
};

std::uint32_t WordsFor(std::size_t bytes) {
    return static_cast<std::uint32_t>((bytes + sizeof(std::uint32_t) - 1u) / sizeof(std::uint32_t));
}

}

MslProgram EmitMsl(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const CompiledBindingLayout& bindings, const ShaderTargetOptions& target) {
    return Emitter(program, inputInfo, bindings, target).Emit();
}

std::string_view MslInterpolationText() {
    return InterpolatePrelude;
}

bool WritesNoMslText(IrOpcode opcode) {
    switch (opcode) {
        case IrOpcode::Reference:
        case IrOpcode::ReferenceU32:
        case IrOpcode::Identity:
        case IrOpcode::Void:
        case IrOpcode::ControlNop:
        case IrOpcode::Waitcnt:
        case IrOpcode::InstPrefetch:
        case IrOpcode::Sendmsg:
        case IrOpcode::TtraceData: return true;
        default: return false;
    }
}

bool IsMslModuleWords(std::span<const std::uint32_t> words) {
    return !words.empty() && words[0] == MslModuleMagic;
}

namespace {

std::vector<std::uint32_t> AppendWords(const std::vector<MslAppendOutput>& appends) {
    std::vector<std::uint32_t> words;
    for (const auto& output : appends) {
        words.push_back(output.counterElement);
        words.push_back(output.recordElement);
        words.push_back(static_cast<std::uint32_t>(output.stores.size()));
        for (const auto& store : output.stores) {
            words.push_back(static_cast<std::uint32_t>(store.index));
            words.push_back(store.offset);
            words.push_back(store.bytes);
        }
    }
    return words;
}

struct MslModuleLayout {
    std::size_t entryBytes = 0;
    std::size_t sourceBytes = 0;
    std::size_t entryWords = 0;
    std::size_t sourceWords = 0;
    std::size_t appendWords = 0;

    std::size_t tableWords = 0;

    std::size_t Appends() const { return MslModuleHeaderWords + entryWords + sourceWords + 1u; }
    std::size_t Table() const { return Appends() + appendWords; }
};

MslModuleLayout ModuleLayout(std::span<const std::uint32_t> words) {
    if (words.size() < MslModuleHeaderWords || words[0] != MslModuleMagic) throw std::runtime_error("the shader module is not an MSL module");
    if (words[1] != MslModuleFormat) throw std::runtime_error("MSL module format " + std::to_string(words[1]) + " is not format " + std::to_string(MslModuleFormat));
    MslModuleLayout layout{words[6], words[7], WordsFor(words[6]), WordsFor(words[7]), 0};
    const auto mismatch = [&] { return std::runtime_error("the MSL module's lengths do not match its " + std::to_string(words.size()) + " words"); };
    auto rest = words.size() - MslModuleHeaderWords;
    if (layout.entryBytes == 0 || rest < layout.entryWords || rest - layout.entryWords <= layout.sourceWords) throw mismatch();
    rest -= layout.entryWords + layout.sourceWords + 1u;
    layout.appendWords = words[layout.Appends() - 1u];
    if (rest < layout.appendWords) throw mismatch();
    rest -= layout.appendWords;
    if ((words[8] & MslModuleArgumentTableFlag) != 0u) {
        if (rest < 2u || (rest - 2u) % 3u != 0u || (rest - 2u) / 3u != words[layout.Table() + 1u]) throw mismatch();
        layout.tableWords = rest;
        rest = 0;
    }
    if (rest != 0u) throw mismatch();
    return layout;
}

std::vector<std::uint32_t> TableWords(const std::optional<ArgumentTableAbi::Layout>& table) {
    if (!table) return {};
    std::vector<std::uint32_t> words{table->bytes, static_cast<std::uint32_t>(table->kinds.size())};
    for (const auto& kind : table->kinds) words.insert(words.end(), {kind.binding, kind.offset, kind.count});
    return words;
}

std::optional<ArgumentTableAbi::Layout> ParseTable(std::span<const std::uint32_t> words) {
    if (words.empty()) return std::nullopt;
    ArgumentTableAbi::Layout table{words[0], {}};
    for (std::size_t at = 2; at < words.size(); at += 3u) table.kinds.push_back({words[at], words[at + 1u], words[at + 2u]});
    return table;
}

std::vector<MslAppendOutput> ParseAppends(std::span<const std::uint32_t> words) {
    std::vector<MslAppendOutput> appends;
    std::size_t at = 0;
    const auto next = [&] {
        if (at >= words.size()) throw std::runtime_error("the MSL module's append outputs are truncated");
        return words[at++];
    };
    while (at < words.size()) {
        MslAppendOutput output;
        output.counterElement = next();
        output.recordElement = next();
        const auto stores = next();
        if (stores > (words.size() - at) / 3u) throw std::runtime_error("the MSL module's append outputs are truncated");
        for (std::uint32_t store = 0; store < stores; ++store) {
            MslAppendStore entry;
            entry.index = static_cast<std::int32_t>(next());
            entry.offset = next();
            entry.bytes = next();
            output.stores.push_back(entry);
        }
        appends.push_back(std::move(output));
    }
    return appends;
}

}

std::vector<std::uint32_t> PackMslModuleWords(const MslProgram& program) {
    if (program.entryPoint.empty() || program.entryPoint.size() > 0xffffffffu || program.source.size() > 0xffffffffu) throw std::runtime_error("an MSL module needs an entry point and at most 4 GiB of source");
    const auto entryWords = WordsFor(program.entryPoint.size());
    const auto sourceWords = WordsFor(program.source.size());
    const auto appends = AppendWords(program.appends);
    const auto table = TableWords(program.argumentTable);
    std::vector<std::uint32_t> words(MslModuleHeaderWords + entryWords + sourceWords + 1u + appends.size() + table.size(), 0u);
    words[0] = MslModuleMagic;
    words[1] = MslModuleFormat;
    words[2] = program.tessellationModes;
    words[3] = program.workgroup[0];
    words[4] = program.workgroup[1];
    words[5] = program.workgroup[2];
    words[6] = static_cast<std::uint32_t>(program.entryPoint.size());
    words[7] = static_cast<std::uint32_t>(program.source.size());
    words[8] = (program.storesMemory ? MslModuleStoresMemoryFlag : 0u) | (program.expandsRectLists ? MslModuleExpandsRectListsFlag : 0u) | (program.readsBarycentrics ? MslModuleReadsBarycentricsFlag : 0u) | (program.pullsVertexAttributes ? MslModulePullsVertexAttributesFlag : 0u) | (program.drawsRectLists ? MslModuleDrawsRectListsFlag : 0u) | (program.argumentTable ? MslModuleArgumentTableFlag : 0u) | (static_cast<std::uint32_t>(program.rectListRefusal) << MslModuleRectListRefusalShift);
    std::memcpy(words.data() + MslModuleHeaderWords, program.entryPoint.data(), program.entryPoint.size());
    std::memcpy(words.data() + MslModuleHeaderWords + entryWords, program.source.data(), program.source.size());
    auto tail = words.begin() + static_cast<std::ptrdiff_t>(MslModuleHeaderWords + entryWords + sourceWords);
    *tail++ = static_cast<std::uint32_t>(appends.size());
    std::copy(table.begin(), table.end(), std::copy(appends.begin(), appends.end(), tail));
    return words;
}

MslProgram UnpackMslModuleWords(std::span<const std::uint32_t> words) {
    const auto layout = ModuleLayout(words);
    MslProgram program;
    program.workgroup = {words[3], words[4], words[5]};
    program.tessellationModes = words[2];
    program.storesMemory = (words[8] & MslModuleStoresMemoryFlag) != 0u;
    program.expandsRectLists = (words[8] & MslModuleExpandsRectListsFlag) != 0u;
    program.readsBarycentrics = (words[8] & MslModuleReadsBarycentricsFlag) != 0u;
    program.pullsVertexAttributes = (words[8] & MslModulePullsVertexAttributesFlag) != 0u;
    program.drawsRectLists = (words[8] & MslModuleDrawsRectListsFlag) != 0u;
    program.rectListRefusal = static_cast<MslRectListRefusal>((words[8] >> MslModuleRectListRefusalShift) & 0xffu);
    program.entryPoint.assign(reinterpret_cast<const char*>(words.data() + MslModuleHeaderWords), layout.entryBytes);
    program.source.assign(reinterpret_cast<const char*>(words.data() + MslModuleHeaderWords + layout.entryWords), layout.sourceBytes);
    program.appends = ParseAppends(words.subspan(layout.Appends(), layout.appendWords));
    program.argumentTable = ParseTable(words.subspan(layout.Table(), layout.tableWords));
    return program;
}

bool MslModuleStoresMemory(std::span<const std::uint32_t> words) {
    ModuleLayout(words);
    return (words[8] & MslModuleStoresMemoryFlag) != 0u;
}

std::optional<ArgumentTableAbi::Layout> MslModuleArgumentTable(std::span<const std::uint32_t> words) {
    const auto layout = ModuleLayout(words);
    return ParseTable(words.subspan(layout.Table(), layout.tableWords));
}

bool MslModuleExpandsRectLists(std::span<const std::uint32_t> words) {
    ModuleLayout(words);
    return (words[8] & MslModuleExpandsRectListsFlag) != 0u;
}

std::string_view MslModuleRectListRefusal(std::span<const std::uint32_t> words) {
    ModuleLayout(words);
    if ((words[8] & MslModuleExpandsRectListsFlag) != 0u) return {};
    switch (static_cast<MslRectListRefusal>((words[8] >> MslModuleRectListRefusalShift) & 0xffu)) {
    case MslRectListRefusal::NotVertex: return "its program is not a vertex function";
    case MslRectListRefusal::Layer: return "its vertex function writes the layer";
    case MslRectListRefusal::ViewportIndex: return "its vertex function writes the viewport index";
    case MslRectListRefusal::Resources: return "its vertex function writes memory or images";
    case MslRectListRefusal::Unrecorded: break;
    }
    return "its vertex function cannot expand rect lists";
}

bool MslModuleReadsBarycentrics(std::span<const std::uint32_t> words) {
    ModuleLayout(words);
    return (words[8] & MslModuleReadsBarycentricsFlag) != 0u;
}

bool MslModuleDrawsRectLists(std::span<const std::uint32_t> words) {
    ModuleLayout(words);
    return (words[8] & MslModuleDrawsRectListsFlag) != 0u;
}

bool MslModulePullsVertexAttributes(std::span<const std::uint32_t> words) {
    ModuleLayout(words);
    return (words[8] & MslModulePullsVertexAttributesFlag) != 0u;
}

std::optional<MslTessellationModes> MslModuleTessellationModes(std::span<const std::uint32_t> words) {
    ModuleLayout(words);
    const auto word = words[2];
    if ((word & MslModuleTessellationFlag) == 0u) return std::nullopt;
    const MslTessellationModes modes{word & 3u, (word >> 2u) & 3u, (word >> 4u) & 3u, (word >> 8u) & 0xffu, (word >> 16u) & 0xffu};
    if (modes.outputControlPoints > MslModuleMaxControlPoints || modes.inputControlPoints > MslModuleMaxControlPoints) throw std::runtime_error("the MSL module declares patches of " + std::to_string(modes.inputControlPoints) + " input and " + std::to_string(modes.outputControlPoints) + " output control points, more than " + std::to_string(MslModuleMaxControlPoints));
    return modes;
}

std::uint32_t MslBufferFormatBytes(std::uint32_t format) {
    if (format == 0u || format > static_cast<std::uint32_t>(IrBufferFormat::Format32_32_32_32Float)) return 0u;
    return GetFormatInfo(static_cast<IrBufferFormat>(format)).byteSize;
}

std::string MslSpecializationDefine(std::uint32_t id, std::uint32_t value) {
    return "#define " + Spec(id) + " " + Hex(value) + "\n";
}

static std::set<std::uint32_t> NamedSpecs(std::string_view source) {
    constexpr std::string_view prefix = "APS5_SPEC_";
    std::set<std::uint32_t> ids;
    for (auto at = source.find(prefix); at != std::string_view::npos; at = source.find(prefix, at)) {
        at += prefix.size();
        std::uint32_t id = 0;
        const auto parsed = std::from_chars(source.data() + at, source.data() + source.size(), id);
        if (parsed.ec == std::errc{}) ids.insert(id);
    }
    return ids;
}

static void CheckFixedValue(const PipelineSpecializationConstant& constant) {
    namespace Code = ReversedBlendCode;
    if (constant.id == PipelineSpecialization::DualSourceBlend && constant.value > 1u) throw std::runtime_error("invalid prepared dual-source blend flag");
    if (constant.id == PipelineSpecialization::ReversedBlend) {
        const auto known = Code::Enable | (Code::Routes << Code::ColorShift) | (Code::Routes << Code::SecondShift);
        if ((constant.value & ~known) != 0u || (constant.value != 0u && (constant.value & Code::Enable) == 0u)) throw std::runtime_error("invalid prepared reversed-order blend");
    }
    if (constant.id >= PipelineSpecialization::ExportPackingBase && constant.id < PipelineSpecialization::ExportPackingBase + ColorTargets && constant.value > static_cast<std::uint32_t>(ColorExportPacking::UintMask10_10_10_2)) throw std::runtime_error("invalid prepared fragment export packing");
}

bool MslNamesAtomicLockTable(std::string_view source) {
    return std::ranges::any_of(NamedSpecs(source), PipelineSpecialization::IsAtomicLockTable);
}

std::vector<std::uint32_t> MslPipelineConstants(std::string_view source) {
    std::vector<std::uint32_t> ids;
    for (const auto id : NamedSpecs(source)) {
        if (PipelineSpecialization::IsPipelineSupplied(id)) ids.push_back(id);
    }
    return ids;
}

std::vector<std::uint32_t> SpecializeMslModule(std::span<const std::uint32_t> words, std::span<const PipelineSpecializationConstant> constants) {
    auto program = UnpackMslModuleWords(words);
    const auto used = NamedSpecs(program.source);
    std::set<std::uint32_t> supplied;
    std::string defines;
    for (const auto& constant : constants) {
        if (!supplied.insert(constant.id).second) throw std::runtime_error("duplicate prepared specialization ID " + Decimal(constant.id));
        if (PipelineSpecialization::IsDispatchSupplied(constant.id) || PipelineSpecialization::IsAtomicLockTable(constant.id)) throw std::runtime_error("specialization value " + Decimal(constant.id) + " is supplied with the pipeline, not prepared");
        CheckFixedValue(constant);
        if (!PipelineSpecialization::IsPipelineSupplied(constant.id) && used.contains(constant.id)) defines += MslSpecializationDefine(constant.id, constant.value);
    }
    for (const auto id : used) {
        if (PipelineSpecialization::IsDispatchSupplied(id) || PipelineSpecialization::IsAtomicLockTable(id) || PipelineSpecialization::IsPipelineSupplied(id) || supplied.contains(id)) continue;
        throw std::runtime_error("missing prepared specialization value " + Decimal(id));
    }
    program.source.insert(0, defines);
    return PackMslModuleWords(program);
}

void NoteMslCoverage(const char* outcome) {
    static std::mutex mutex;
    static std::map<std::string, std::uint64_t> counts;
    std::uint64_t count = 0;
    {
        std::lock_guard lock(mutex);
        count = ++counts[outcome];
    }
    if (std::has_single_bit(count)) std::fprintf(stderr, "[msl-emitter] %s: %llu\n", outcome, static_cast<unsigned long long>(count));
}


static const char* RouteStage(IrShaderStage stage) {
    switch (stage) {
    case IrShaderStage::Compute: return "compute";
    case IrShaderStage::Vertex: return "vertex";
    case IrShaderStage::Pixel: return "pixel";
    case IrShaderStage::Mesh: return "mesh";
    case IrShaderStage::Local: return "local";
    case IrShaderStage::TessellationControl: return "tessellation control";
    case IrShaderStage::TessellationEvaluation: return "tessellation evaluation";
    default: return "other";
    }
}

struct BarrierFlows {
    std::mutex mutex;
    std::set<std::pair<std::uint64_t, BarrierUse>> seen;
    std::array<std::array<std::uint64_t, 3>, 5> counts{};
};

static std::string BarrierSummary(const BarrierFlows& flows) {
    const auto part = [&](BarrierUse use) {
        const auto& [programs, groups, divergent] = flows.counts[static_cast<std::size_t>(use)];
        return std::to_string(programs) + " (over several subgroups " + std::to_string(groups) + ", reached by only some lanes " + std::to_string(divergent) + ")";
    };
    return "compute programs without a barrier " + std::to_string(flows.counts[static_cast<std::size_t>(BarrierUse::None)][0]) + ", with lane-ordered LDS atomics " + part(BarrierUse::Rounds) + ", with wave LDS barriers " + part(BarrierUse::WaveLds) + ", with s_barrier " + part(BarrierUse::Guest) + ", with scalar branches the wave votes on " + std::to_string(flows.counts[static_cast<std::size_t>(BarrierUse::Votes)][0]);
}

static void NoteBarrierFlow(BarrierUse use, std::uint64_t program, bool severalSubgroups, const std::string& reason) {
    static auto* flows = new BarrierFlows;
    static const int registered = std::atexit([] {
        std::lock_guard lock(flows->mutex);
        std::fprintf(stderr, "[barrier-flow] at exit: %s\n", BarrierSummary(*flows).c_str());
    });
    static_cast<void>(registered);
    std::lock_guard lock(flows->mutex);
    if (!flows->seen.emplace(program, use).second) return;
    auto& counts = flows->counts[static_cast<std::size_t>(use)];
    ++counts[0];
    counts[1] += severalSubgroups ? 1u : 0u;
    if (reason.empty()) return;
    ++counts[2];
    const char* name = use == BarrierUse::Rounds ? "lane-ordered LDS atomics" : use == BarrierUse::WaveLds ? "wave LDS barrier" : "s_barrier";
    std::fprintf(stderr, "[barrier-flow] program %016llx %s%s: %s\n", static_cast<unsigned long long>(program), name, severalSubgroups ? " over several subgroups" : "", reason.c_str());
}

struct ShaderRoutes {
    std::mutex mutex;
    std::set<std::tuple<std::uint64_t, IrShaderStage, bool>> seen;
    std::map<IrShaderStage, std::uint64_t> written;
    std::map<std::string, std::uint64_t, std::less<>> refused;
    std::uint64_t refusals = 0;
    std::uint64_t compiled = 0;
    std::uint64_t spirvWritten = 0;
    std::atomic<bool> changed{false};
    std::chrono::steady_clock::time_point reported{};
};

static ShaderRoutes& Routes() {
    static auto* routes = new ShaderRoutes;
    return *routes;
}

static std::string RouteSummary(const ShaderRoutes& routes) {
    std::uint64_t total = 0;
    std::string stages;
    for (const auto& [stage, count] : routes.written) {
        total += count;
        stages += (stages.empty() ? " (" : ", ") + std::string(RouteStage(stage)) + " " + std::to_string(count);
    }
    if (!stages.empty()) stages += ")";
    std::vector<std::pair<std::string, std::uint64_t>> reasons(routes.refused.begin(), routes.refused.end());
    std::ranges::stable_sort(reasons, [](const auto& left, const auto& right) { return left.second > right.second; });
    std::string why;
    for (const auto& [reason, count] : reasons) why += (why.empty() ? ": " : ", ") + reason + " " + std::to_string(count);
    return "SPIR-V modules written " + std::to_string(routes.spirvWritten) + " for " + std::to_string(routes.compiled) + " compiled programs, programs on MSL " + std::to_string(total) + stages + ", on SPIR-V " + std::to_string(routes.refusals) + why;
}

static void PrintRoutesAtExit() {
    static const int registered = std::atexit([] {
        auto& all = Routes();
        std::lock_guard lock(all.mutex);
        std::fprintf(stderr, "[shader-route] at exit: %s\n", RouteSummary(all).c_str());
    });
    static_cast<void>(registered);
}

void NoteCompiledProgram(bool spirvWritten) {
    auto& routes = Routes();
    PrintRoutesAtExit();
    std::lock_guard lock(routes.mutex);
    ++routes.compiled;
    if (spirvWritten) ++routes.spirvWritten;
    routes.changed.store(true, std::memory_order_relaxed);
}

void NoteShaderRoute(IrShaderStage stage, std::uint64_t program, std::string_view refusal) {
    auto& routes = Routes();
    PrintRoutesAtExit();
    std::lock_guard lock(routes.mutex);
    if (!routes.seen.emplace(program, stage, refusal.empty()).second) return;
    if (refusal.empty()) {
        ++routes.written[stage];
    } else {
        ++routes.refusals;
        ++routes.refused[std::string(RouteStage(stage)) + " " + std::string(refusal)];
        std::fprintf(stderr, "[shader-route] %s program %016llx on SPIR-V: %.*s\n", RouteStage(stage), static_cast<unsigned long long>(program), static_cast<int>(refusal.size()), refusal.data());
    }
    routes.changed.store(true, std::memory_order_relaxed);
}

void RequireMetalText(IrShaderStage stage, std::uint64_t program, std::uint64_t address, std::string_view refusal) {
    if (refusal.empty()) return;
    char name[64];
    std::snprintf(name, sizeof(name), " program %016llx", static_cast<unsigned long long>(program));
    std::string text = std::string(RouteStage(stage)) + name;
    if (address != 0u) {
        std::snprintf(name, sizeof(name), " at 0x%llx", static_cast<unsigned long long>(address));
        text += name;
    }
    throw std::runtime_error("AnyPS5 cannot run one of the game's graphics programs yet: " + text + " cannot run on Metal: " + std::string(refusal));
}

std::string ShaderRouteSummary() {
    auto& routes = Routes();
    std::lock_guard lock(routes.mutex);
    return RouteSummary(routes);
}

void ReportShaderRoutes() {
    auto& routes = Routes();
    if (!routes.changed.load(std::memory_order_relaxed)) return;
    std::string summary;
    {
        std::lock_guard lock(routes.mutex);
        const auto now = std::chrono::steady_clock::now();
        if (now - routes.reported < std::chrono::seconds(10)) return;
        routes.reported = now;
        routes.changed.store(false, std::memory_order_relaxed);
        summary = RouteSummary(routes);
    }
    std::fprintf(stderr, "[shader-route] %s\n", summary.c_str());
}

}
