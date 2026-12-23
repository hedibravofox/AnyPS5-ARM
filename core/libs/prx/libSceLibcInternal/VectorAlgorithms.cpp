#include "prx/libSceLibcInternal/include/VectorAlgorithms.hpp"
#include "prx/libc/include/General.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#if defined(__aarch64__)
#include "prx/libc/include/GuestCpu.hpp"
#include <bit>
#include <type_traits>
#else
#include <emmintrin.h>
#endif

namespace {

#if defined(__aarch64__)
using Floats = std::array<float, 4>;
using Doubles = std::array<double, 2>;

template<typename TValue>
struct Lane {
    TValue value;
    bool nan;
    std::int64_t key;
};

template<typename TValue>
Lane<TValue> Classify(TValue value, bool flush, bool& signaling, bool& denormal) {
    using Bits = std::conditional_t<sizeof(TValue) == 4, std::uint32_t, std::uint64_t>;
    constexpr Bits sign = Bits{1} << (sizeof(Bits) * 8 - 1);
    constexpr Bits exponent = static_cast<Bits>(sizeof(TValue) == 4 ? 0x7f800000ull : 0x7ff0000000000000ull);
    constexpr Bits quiet = static_cast<Bits>(sizeof(TValue) == 4 ? 0x00400000ull : 0x0008000000000000ull);
    constexpr Bits mantissa = ~(sign | exponent);
    auto bits = std::bit_cast<Bits>(value);
    asm("" : "+r"(bits));
    const bool nan = (bits & exponent) == exponent && (bits & mantissa) != 0;
    if (nan && (bits & quiet) == 0) signaling = true;
    if ((bits & exponent) == 0 && (bits & mantissa) != 0) {
        if (flush) bits &= sign;
        else denormal = true;
    }
    const auto magnitude = static_cast<std::int64_t>(bits & ~sign);
    return {std::bit_cast<TValue>(bits), nan, (bits & sign) != 0 ? -magnitude : magnitude};
}

template<typename TValue>
struct Operands {
    Lane<TValue> first;
    Lane<TValue> second;
    bool unordered;
};

template<typename TValue>
Operands<TValue> Prepare(TValue first, TValue second, bool signalsOnQuiet, std::uint64_t& raised) {
    const bool flush = GuestCpu::DenormalsAreZero();
    bool signaling = false;
    bool denormal = false;
    const auto left = Classify(first, flush, signaling, denormal);
    const auto right = Classify(second, flush, signaling, denormal);
    const bool unordered = left.nan || right.nan;
    if (signaling || (unordered && signalsOnQuiet)) raised |= GuestCpu::FpsrInvalid;
    else if (denormal && !unordered) raised |= GuestCpu::FpsrDenormal;
    return {left, right, unordered};
}

template<typename TValue>
bool Less(const Operands<TValue>& operands) { return !operands.unordered && operands.first.key < operands.second.key; }

template<typename TValue>
bool Equal(const Operands<TValue>& operands) { return !operands.unordered && operands.first.key == operands.second.key; }

template<bool TMinimum, typename TValue>
TValue Select(const Operands<TValue>& operands) {
    const bool first = TMinimum ? Less(operands) : Less(Operands<TValue>{operands.second, operands.first, operands.unordered});
    return first ? operands.first.value : operands.second.value;
}

void Raise(std::uint64_t raised) {
    if ((raised & GuestCpu::FpsrDenormal) != 0) GuestCpu::RaiseDenormalOperand();
    if ((raised & GuestCpu::FpsrInvalid) != 0) GuestCpu::SetFpsr(GuestCpu::Fpsr() | GuestCpu::FpsrInvalid);
}

template<bool TMinimum, typename TVector>
TVector PackedSelect(TVector first, TVector second) {
    std::uint64_t raised = 0;
    TVector result = first;
    for (std::size_t lane = 0; lane < first.size(); ++lane) result[lane] = Select<TMinimum>(Prepare(first[lane], second[lane], true, raised));
    Raise(raised);
    return result;
}

template<bool TMinimum, typename TVector>
TVector ScalarSelect(TVector first, TVector second) {
    std::uint64_t raised = 0;
    first[0] = Select<TMinimum>(Prepare(first[0], second[0], true, raised));
    Raise(raised);
    return first;
}

Floats PackedMin(Floats first, Floats second) { return PackedSelect<true>(first, second); }
Doubles PackedMin(Doubles first, Doubles second) { return PackedSelect<true>(first, second); }
Floats PackedMax(Floats first, Floats second) { return PackedSelect<false>(first, second); }
Doubles PackedMax(Doubles first, Doubles second) { return PackedSelect<false>(first, second); }
Floats ScalarMin(Floats first, Floats second) { return ScalarSelect<true>(first, second); }
Doubles ScalarMin(Doubles first, Doubles second) { return ScalarSelect<true>(first, second); }
Floats ScalarMax(Floats first, Floats second) { return ScalarSelect<false>(first, second); }
Doubles ScalarMax(Doubles first, Doubles second) { return ScalarSelect<false>(first, second); }

Floats Scalar(float value) { return Floats{value, 0.0f, 0.0f, 0.0f}; }
Doubles Scalar(double value) { return Doubles{value, 0.0}; }
float ScalarValue(Floats value) { return value[0]; }
double ScalarValue(Doubles value) { return value[0]; }

template<typename TValue>
auto LoadScalar(const unsigned char* address) {
    TValue value;
    std::memcpy(&value, address, sizeof(value));
    return Scalar(value);
}

template<typename TValue>
auto LoadPacked(const unsigned char* address) {
    if constexpr (sizeof(TValue) == 4) {
        Floats value;
        std::memcpy(&value, address, sizeof(value));
        return value;
    } else {
        Doubles value;
        std::memcpy(&value, address, sizeof(value));
        return value;
    }
}

Floats SwapHalves(Floats value) { return {value[2], value[3], value[0], value[1]}; }
Floats SwapPairs(Floats value) { return {value[1], value[0], value[3], value[2]}; }
Floats OddLanes(Floats value) { return {value[1], value[1], value[3], value[3]}; }
Doubles SwapHalves(Doubles value) { return {value[1], value[0]}; }
Doubles HighLane(Doubles value) { return {value[1], value[1]}; }

template<bool TLess, typename TVector>
int CompareMask(TVector first, TVector second) {
    std::uint64_t raised = 0;
    int mask = 0;
    for (std::size_t lane = 0; lane < first.size(); ++lane) {
        const auto operands = Prepare(first[lane], second[lane], TLess, raised);
        if (TLess ? Less(operands) : Equal(operands)) mask |= 1 << lane;
    }
    Raise(raised);
    return mask;
}

template<bool TOrEqual, typename TVector>
bool CompareLow(TVector first, TVector second) {
    std::uint64_t raised = 0;
    const auto operands = Prepare(first[0], second[0], false, raised);
    Raise(raised);
    const Operands<typename TVector::value_type> swapped{operands.second, operands.first, operands.unordered};
    return Less(swapped) || (TOrEqual && Equal(operands));
}

int LessMask(Floats first, Floats second) { return CompareMask<true>(first, second); }
int LessMask(Doubles first, Doubles second) { return CompareMask<true>(first, second); }
int EqualMask(Floats first, Floats second) { return CompareMask<false>(first, second); }
int EqualMask(Doubles first, Doubles second) { return CompareMask<false>(first, second); }
bool Greater(Floats first, Floats second) { return CompareLow<false>(first, second); }
bool Greater(Doubles first, Doubles second) { return CompareLow<false>(first, second); }
bool GreaterEqual(Floats first, Floats second) { return CompareLow<true>(first, second); }
bool GreaterEqual(Doubles first, Doubles second) { return CompareLow<true>(first, second); }

template<typename TVector>
void ForceEvaluation(TVector) {}

template<typename TVector>
TVector LastMaximum(TVector value, TVector current) {
    std::uint64_t raised = 0;
    const auto operands = Prepare(current[0], value[0], true, raised);
    Raise(raised);
    if (!Less(operands) && !Equal(operands)) value[0] = current[0];
    return value;
}
#else
using Floats = __m128;
using Doubles = __m128d;

Floats PackedMin(Floats first, Floats second) { return _mm_min_ps(first, second); }
Doubles PackedMin(Doubles first, Doubles second) { return _mm_min_pd(first, second); }
Floats PackedMax(Floats first, Floats second) { return _mm_max_ps(first, second); }
Doubles PackedMax(Doubles first, Doubles second) { return _mm_max_pd(first, second); }
Floats ScalarMin(Floats first, Floats second) { return _mm_min_ss(first, second); }
Doubles ScalarMin(Doubles first, Doubles second) { return _mm_min_sd(first, second); }
Floats ScalarMax(Floats first, Floats second) { return _mm_max_ss(first, second); }
Doubles ScalarMax(Doubles first, Doubles second) { return _mm_max_sd(first, second); }

Floats Scalar(float value) { return _mm_set_ss(value); }
Doubles Scalar(double value) { return _mm_set_sd(value); }
float ScalarValue(Floats value) { return _mm_cvtss_f32(value); }
double ScalarValue(Doubles value) { return _mm_cvtsd_f64(value); }

template<typename TValue>
auto LoadScalar(const unsigned char* address) {
    if constexpr (sizeof(TValue) == 4) return _mm_load_ss(reinterpret_cast<const float*>(address));
    else return _mm_load_sd(reinterpret_cast<const double*>(address));
}

template<typename TValue>
auto LoadPacked(const unsigned char* address) {
    if constexpr (sizeof(TValue) == 4) return _mm_loadu_ps(reinterpret_cast<const float*>(address));
    else return _mm_loadu_pd(reinterpret_cast<const double*>(address));
}

Floats SwapHalves(Floats value) { return _mm_shuffle_ps(value, value, _MM_SHUFFLE(1, 0, 3, 2)); }
Floats SwapPairs(Floats value) { return _mm_shuffle_ps(value, value, _MM_SHUFFLE(2, 3, 0, 1)); }
Floats OddLanes(Floats value) { return _mm_shuffle_ps(value, value, _MM_SHUFFLE(3, 3, 1, 1)); }
Doubles SwapHalves(Doubles value) { return _mm_shuffle_pd(value, value, 1); }
Doubles HighLane(Doubles value) { return _mm_unpackhi_pd(value, value); }

int LessMask(Floats first, Floats second) { return _mm_movemask_ps(_mm_cmplt_ps(first, second)); }
int LessMask(Doubles first, Doubles second) { return _mm_movemask_pd(_mm_cmplt_pd(first, second)); }
int EqualMask(Floats first, Floats second) { return _mm_movemask_ps(_mm_cmpeq_ps(first, second)); }
int EqualMask(Doubles first, Doubles second) { return _mm_movemask_pd(_mm_cmpeq_pd(first, second)); }
bool Greater(Floats first, Floats second) { return _mm_ucomigt_ss(first, second); }
bool Greater(Doubles first, Doubles second) { return _mm_ucomigt_sd(first, second); }
bool GreaterEqual(Floats first, Floats second) { return _mm_ucomige_ss(first, second); }
bool GreaterEqual(Doubles first, Doubles second) { return _mm_ucomige_sd(first, second); }

template<typename TVector>
void ForceEvaluation(TVector value) {
    asm volatile("" : : "x"(value));
}

Floats LastMaximum(Floats value, Floats current) {
    const auto keep = _mm_cmpnle_ss(current, value);
    return _mm_or_ps(_mm_and_ps(keep, current), _mm_andnot_ps(keep, value));
}

Doubles LastMaximum(Doubles value, Doubles current) {
    const auto keep = _mm_cmpnle_sd(current, value);
    return _mm_or_pd(_mm_and_pd(keep, current), _mm_andnot_pd(keep, value));
}
#endif

template<typename TValue>
bool IsValidRange(const void* first, const void* last) {
    const auto beginAddress = reinterpret_cast<std::uintptr_t>(first);
    const auto endAddress = reinterpret_cast<std::uintptr_t>(last);
    return endAddress >= beginAddress && (endAddress - beginAddress) % sizeof(TValue) == 0;
}

template<bool TMinimum, typename TVector>
TVector PackedExtremum(TVector first, TVector second) {
    if constexpr (TMinimum) return PackedMin(first, second);
    else return PackedMax(first, second);
}

template<bool TMinimum, typename TVector>
TVector ScalarExtremum(TVector first, TVector second) {
    if constexpr (TMinimum) return ScalarMin(first, second);
    else return ScalarMax(first, second);
}

template<typename TValue, bool TMinimum>
TValue ValueExtremum(const void* first, const void* last, const char* name) {
    if (!first || !last || first == last || !IsValidRange<TValue>(first, last)) NotImplemented_nid_no_patch(name);
    auto* current = static_cast<const unsigned char*>(first);
    const auto* end = static_cast<const unsigned char*>(last);
    auto result = LoadScalar<TValue>(current);
    if (end - current >= 16) {
        result = LoadPacked<TValue>(current);
        current += 16;
        while (end - current >= 16) {
            result = PackedExtremum<TMinimum>(result, LoadPacked<TValue>(current));
            current += 16;
        }
        if constexpr (sizeof(TValue) == 4) {
            result = PackedExtremum<TMinimum>(result, SwapHalves(result));
            result = ScalarExtremum<TMinimum>(result, OddLanes(result));
        } else {
            result = ScalarExtremum<TMinimum>(result, HighLane(result));
        }
    } else {
        current += sizeof(TValue);
    }
    for (; current != end; current += sizeof(TValue)) result = ScalarExtremum<TMinimum>(LoadScalar<TValue>(current), result);
    return ScalarValue(result);
}

template<bool TMinimum>
Floats ReduceLanes(Floats value) {
    value = PackedExtremum<TMinimum>(value, SwapHalves(value));
    return PackedExtremum<TMinimum>(value, SwapPairs(value));
}

template<bool TMinimum>
Doubles ReduceLanes(Doubles value) {
    return PackedExtremum<TMinimum>(value, SwapHalves(value));
}

template<bool TMinimum>
Floats ReduceValue(Floats value) {
    value = PackedExtremum<TMinimum>(value, SwapHalves(value));
    return ScalarExtremum<TMinimum>(value, OddLanes(value));
}

template<bool TMinimum>
Doubles ReduceValue(Doubles value) {
    return ScalarExtremum<TMinimum>(value, HighLane(value));
}

template<typename TValue>
auto PairExtremum(const void* first, const void* last, const char* name) {
    if (!first || !last || first == last || !IsValidRange<TValue>(first, last)) NotImplemented_nid_no_patch(name);
    auto* current = static_cast<const unsigned char*>(first);
    const auto* end = static_cast<const unsigned char*>(last);
    auto minimum = LoadScalar<TValue>(current);
    auto maximum = minimum;
    if (end - current >= 16) {
        minimum = LoadPacked<TValue>(current);
        maximum = minimum;
        current += 16;
        while (end - current >= 16) {
            const auto next = LoadPacked<TValue>(current);
            minimum = PackedExtremum<true>(minimum, next);
            maximum = PackedExtremum<false>(maximum, next);
            current += 16;
        }
        minimum = ReduceValue<true>(minimum);
        maximum = ReduceValue<false>(maximum);
    } else current += sizeof(TValue);
    for (; current != end; current += sizeof(TValue)) {
        const auto next = LoadScalar<TValue>(current);
        minimum = ScalarExtremum<true>(next, minimum);
        maximum = ScalarExtremum<false>(next, maximum);
    }
    if constexpr (sizeof(TValue) == 4) return MinMaxFloat{ScalarValue(minimum), ScalarValue(maximum)};
    else return MinMaxDouble{ScalarValue(minimum), ScalarValue(maximum)};
}

template<typename TValue, bool TLast>
const unsigned char* SelectElement(const unsigned char* first, const std::array<std::uint64_t, 4>& indices, int mask, const char* name) {
    constexpr std::size_t lanes = 16 / sizeof(TValue);
    std::size_t selected = lanes;
    for (std::size_t lane = 0; lane < lanes; ++lane) {
        if (!(mask & (1 << lane))) continue;
        if (selected == lanes || (TLast ? indices[lane] >= indices[selected] : indices[lane] < indices[selected])) selected = lane;
    }
    if (selected == lanes) {
        if constexpr (sizeof(TValue) == 4 || TLast) NotImplemented_nid_no_patch(name);
        else selected = 0;
    }
    return first + indices[selected] * 16 + selected * sizeof(TValue);
}

template<typename TValue, bool TMinimum, bool TMaximum, bool TLastMaximum = false>
MinMaxPointers ElementExtremum(const void* first, const void* last, const char* name) {
    MinMaxPointers result{first, first};
    if (first == last) return result;
    if (!first || !last || !IsValidRange<TValue>(first, last)) NotImplemented_nid_no_patch(name);
    auto* current = static_cast<const unsigned char*>(first);
    const auto* end = static_cast<const unsigned char*>(last);
    auto minimum = Scalar(std::numeric_limits<TValue>::infinity());
    auto maximum = Scalar(-std::numeric_limits<TValue>::infinity());
    const auto* vectorEnd = current + ((end - current) & ~std::ptrdiff_t{15});
    while (current != vectorEnd) {
        const auto remaining = static_cast<std::uint64_t>(vectorEnd - current);
        const auto chunkBytes = sizeof(TValue) == 4 && remaining > (std::uint64_t{1} << 36) ? (std::uint64_t{1} << 36) : remaining;
        const auto* chunk = current;
        const auto* chunkEnd = current + chunkBytes;
        auto minValues = LoadPacked<TValue>(current);
        auto maxValues = minValues;
        std::array<std::uint64_t, 4> minIndices{};
        std::array<std::uint64_t, 4> maxIndices{};
        current += 16;
        for (std::uint64_t block = 1; current != chunkEnd; ++block, current += 16) {
            const auto next = LoadPacked<TValue>(current);
            int minMask = 0;
            int maxMask = 0;
            if constexpr (TMinimum) minMask = LessMask(next, minValues);
            if constexpr (TMaximum) maxMask = TLastMaximum ? LessMask(next, maxValues) : LessMask(maxValues, next);
            if constexpr (TMinimum) minValues = PackedExtremum<true>(minValues, next);
            if constexpr (TMaximum) maxValues = TLastMaximum ? PackedExtremum<false>(next, maxValues) : PackedExtremum<false>(maxValues, next);
            for (std::size_t lane = 0; lane < 16 / sizeof(TValue); ++lane) {
                if constexpr (TMinimum) if (minMask & (1 << lane)) minIndices[lane] = block;
                if constexpr (TMaximum) if (static_cast<bool>(maxMask & (1 << lane)) != TLastMaximum) maxIndices[lane] = block;
            }
        }
        if constexpr (TMinimum) {
            const auto lower = ReduceLanes<true>(minValues);
            if (Greater(minimum, lower)) {
                result.minimum = SelectElement<TValue, false>(chunk, minIndices, EqualMask(lower, minValues), name);
                minimum = lower;
            }
        }
        if constexpr (TMaximum) {
            const auto upper = ReduceLanes<false>(maxValues);
            if (TLastMaximum ? GreaterEqual(upper, maximum) : Greater(upper, maximum)) {
                result.maximum = SelectElement<TValue, TLastMaximum>(chunk, maxIndices, EqualMask(upper, maxValues), name);
                maximum = upper;
            }
        }
    }
    for (; current != end; current += sizeof(TValue)) {
        const auto next = LoadScalar<TValue>(current);
        if constexpr (TMinimum) {
            if (Greater(minimum, next)) result.minimum = current;
            minimum = ScalarExtremum<true>(next, minimum);
        }
        if constexpr (TMaximum) {
            if (TLastMaximum ? GreaterEqual(next, maximum) : Greater(next, maximum)) result.maximum = current;
            if constexpr (TLastMaximum) maximum = LastMaximum(next, maximum);
            else maximum = ScalarExtremum<false>(next, maximum);
        }
    }
    if constexpr (TMinimum) ForceEvaluation(minimum);
    if constexpr (TMaximum) ForceEvaluation(maximum);
    return result;
}

}

extern "C" {

float APS5_VABI __std_min_f_nid_postfix(const void* first, const void* last) { return ValueExtremum<float, true>(first, last, __func__); }
double APS5_VABI __std_min_d_nid_postfix(const void* first, const void* last) { return ValueExtremum<double, true>(first, last, __func__); }
float APS5_VABI __std_max_f_nid_postfix(const void* first, const void* last) { return ValueExtremum<float, false>(first, last, __func__); }
double APS5_VABI __std_max_d_nid_postfix(const void* first, const void* last) { return ValueExtremum<double, false>(first, last, __func__); }

MinMaxFloat APS5_VABI __std_minmax_f_nid_postfix(const void* first, const void* last) {
    return PairExtremum<float>(first, last, __func__);
}

MinMaxDouble APS5_VABI __std_minmax_d_nid_postfix(const void* first, const void* last) {
    return PairExtremum<double>(first, last, __func__);
}

const void* APS5_VABI __std_min_element_f_nid_postfix(const void* first, const void* last, bool) { return ElementExtremum<float, true, false>(first, last, __func__).minimum; }
const void* APS5_VABI __std_min_element_d_nid_postfix(const void* first, const void* last, bool) { return ElementExtremum<double, true, false>(first, last, __func__).minimum; }
const void* APS5_VABI __std_max_element_f_nid_postfix(const void* first, const void* last, bool) { return ElementExtremum<float, false, true>(first, last, __func__).maximum; }
const void* APS5_VABI __std_max_element_d_nid_postfix(const void* first, const void* last, bool) { return ElementExtremum<double, false, true>(first, last, __func__).maximum; }
MinMaxPointers APS5_VABI __std_minmax_element_f_nid_postfix(const void* first, const void* last, bool) { return ElementExtremum<float, true, true, true>(first, last, __func__); }
MinMaxPointers APS5_VABI __std_minmax_element_d_nid_postfix(const void* first, const void* last, bool) { return ElementExtremum<double, true, true, true>(first, last, __func__); }

}
