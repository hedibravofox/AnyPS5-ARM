#if defined(__aarch64__)

#include "prx/libc/src/X87SoftFloat.hpp"

#include <cstring>

namespace X87Arithmetic {

namespace {

template<typename Operation>
auto Run(const bool denormalOperand, const Operation operation) {
    X87SoftFloat::Prepare();
    const auto result = operation();
    X87SoftFloat::Publish(denormalOperand);
    return result;
}

template<typename Operation>
auto RunPair(const X87LongDouble left, const X87LongDouble right, const Operation operation) {
    return Run(left.IsDenormal() || right.IsDenormal(), [&] { return operation(X87SoftFloat::Bits(left), X87SoftFloat::Bits(right)); });
}

}

X87LongDouble FromDouble(const double value) {
    float64_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return X87SoftFloat::FromBits(Run(GuestCpu::IsSubnormalBits(value), [bits] { return f64_to_extF80(bits); }));
}

X87LongDouble FromFloat(const float value) {
    float32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return X87SoftFloat::FromBits(Run(GuestCpu::IsSubnormalBits(value), [bits] { return f32_to_extF80(bits); }));
}

double ToDouble(const X87LongDouble value) {
    const float64_t bits = Run(false, [value] { return extF80_to_f64(X87SoftFloat::Bits(value)); });
    double result;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}

float ToFloat(const X87LongDouble value) {
    const float32_t bits = Run(false, [value] { return extF80_to_f32(X87SoftFloat::Bits(value)); });
    float result;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}

std::int64_t ToSigned(const X87LongDouble value) {
    return Run(false, [value] { return extF80_to_i64_r_minMag(X87SoftFloat::Bits(value), true); });
}

std::uint64_t ToUnsigned(const X87LongDouble value) {
    return Run(false, [value] { return extF80_to_ui64_r_minMag(X87SoftFloat::Bits(value), true); });
}

X87LongDouble Add(const X87LongDouble left, const X87LongDouble right) { return X87SoftFloat::FromBits(RunPair(left, right, extF80_add)); }

X87LongDouble Subtract(const X87LongDouble left, const X87LongDouble right) { return X87SoftFloat::FromBits(RunPair(left, right, extF80_sub)); }

X87LongDouble Multiply(const X87LongDouble left, const X87LongDouble right) { return X87SoftFloat::FromBits(RunPair(left, right, extF80_mul)); }

X87LongDouble Divide(const X87LongDouble left, const X87LongDouble right) { return X87SoftFloat::FromBits(RunPair(left, right, extF80_div)); }

bool Equal(const X87LongDouble left, const X87LongDouble right) { return RunPair(left, right, extF80_eq); }

bool Less(const X87LongDouble left, const X87LongDouble right) { return RunPair(left, right, extF80_lt_quiet); }

bool LessOrEqual(const X87LongDouble left, const X87LongDouble right) { return RunPair(left, right, extF80_le_quiet); }

}

#endif
