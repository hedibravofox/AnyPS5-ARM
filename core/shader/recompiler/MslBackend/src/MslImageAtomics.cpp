#include "MslBackend/MslImageAtomics.hpp"

#include <stdexcept>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view Prelude = R"MSL(
static inline bool aps5_image_inside(texture2d<uint, access::read_write> image, uint2 at)
{
    return at.x < image.get_width() && at.y < image.get_height();
}

static inline bool aps5_image_inside(texture2d_array<uint, access::read_write> image, uint2 at, uint layer)
{
    return at.x < image.get_width() && at.y < image.get_height() && layer < image.get_array_size();
}

static inline bool aps5_image_inside(texture3d<uint, access::read_write> image, uint3 at)
{
    return at.x < image.get_width() && at.y < image.get_height() && at.z < image.get_depth();
}

struct aps5_image_smin
{
    static uint next(uint old, uint value, uint) { return as_type<uint>(min(as_type<int>(old), as_type<int>(value))); }
};

struct aps5_image_smax
{
    static uint next(uint old, uint value, uint) { return as_type<uint>(max(as_type<int>(old), as_type<int>(value))); }
};

struct aps5_image_inc
{
    static uint next(uint old, uint value, uint) { return old >= value ? 0u : old + 1u; }
};

struct aps5_image_dec
{
    static uint next(uint old, uint value, uint) { return (old == 0u || old > value) ? value : old - 1u; }
};

template <bool Maximum, bool Flush>
struct aps5_image_fminmax
{
    static uint next(uint old, uint value, uint) { return aps5_fminmax(old, value, Maximum, Flush); }
};

template <bool Flush>
struct aps5_image_fcmpswap
{
    static uint next(uint old, uint value, uint comparator) { return aps5_float_equal(aps5_float_flush(old, Flush), aps5_float_flush(comparator, Flush)) ? value : old; }
};

template <typename Operation, typename T, typename... C>
static inline uint aps5_image_update(T image, uint value, uint comparator, C... at)
{
    if (!aps5_image_inside(image, at...)) return 0u;
    uint4 expected = image.atomic_load(at...);
    while (true) {
        const uint old = expected.x;
        if (image.atomic_compare_exchange_weak(at..., &expected, uint4(Operation::next(old, value, comparator)))) return old;
    }
}

template <typename T, typename... C>
static inline uint aps5_image_cmpswap(T image, uint value, uint comparator, C... at)
{
    if (!aps5_image_inside(image, at...)) return 0u;
    uint4 expected = uint4(comparator);
    while (!image.atomic_compare_exchange_weak(at..., &expected, uint4(value))) {
        if (expected.x != comparator) return expected.x;
    }
    return comparator;
}

)MSL";

std::string Native(const char* function, const MslImageAtomicOperands& operands) {
    return operands.texture + "." + function + "(" + operands.coordinate + ", uint4(" + operands.value + ")).x";
}

std::string Update(const std::string& operation, const MslImageAtomicOperands& operands) {
    return "aps5_image_update<" + operation + ">(" + operands.texture + ", " + operands.value + ", " + (operands.comparator.empty() ? std::string("0u") : operands.comparator) + ", " + operands.coordinate + ")";
}

}

bool IsMslImageAtomic32(IrOpcode opcode) {
    switch (opcode) {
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
    case IrOpcode::ImageAtomicDec32: return true;
    default: return false;
    }
}

std::string_view MslImageAtomicPrelude() {
    return Prelude;
}

std::string MslImageAtomic32(IrOpcode opcode, const MslImageAtomicOperands& operands) {
    const std::string flush = operands.flushDenormals ? "true" : "false";
    switch (opcode) {
    case IrOpcode::ImageAtomicSwap32: return Native("atomic_exchange", operands);
    case IrOpcode::ImageAtomicIAdd32: return Native("atomic_fetch_add", operands);
    case IrOpcode::ImageAtomicISub32: return Native("atomic_fetch_sub", operands);
    case IrOpcode::ImageAtomicUMin32: return Native("atomic_fetch_min", operands);
    case IrOpcode::ImageAtomicUMax32: return Native("atomic_fetch_max", operands);
    case IrOpcode::ImageAtomicAnd32: return Native("atomic_fetch_and", operands);
    case IrOpcode::ImageAtomicOr32: return Native("atomic_fetch_or", operands);
    case IrOpcode::ImageAtomicXor32: return Native("atomic_fetch_xor", operands);
    case IrOpcode::ImageAtomicSMin32: return Update("aps5_image_smin", operands);
    case IrOpcode::ImageAtomicSMax32: return Update("aps5_image_smax", operands);
    case IrOpcode::ImageAtomicInc32: return Update("aps5_image_inc", operands);
    case IrOpcode::ImageAtomicDec32: return Update("aps5_image_dec", operands);
    case IrOpcode::ImageAtomicFMin32: return Update("aps5_image_fminmax<false, " + flush + ">", operands);
    case IrOpcode::ImageAtomicFMax32: return Update("aps5_image_fminmax<true, " + flush + ">", operands);
    case IrOpcode::ImageAtomicFCmpSwap32: return Update("aps5_image_fcmpswap<" + flush + ">", operands);
    case IrOpcode::ImageAtomicCmpSwap32: return "aps5_image_cmpswap(" + operands.texture + ", " + operands.value + ", " + operands.comparator + ", " + operands.coordinate + ")";
    default: throw std::runtime_error("MSL emitter: the opcode is not a 32-bit image atomic");
    }
}

}
