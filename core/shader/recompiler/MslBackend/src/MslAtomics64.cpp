#include "MslBackend/MslAtomics64.hpp"

#include <stdexcept>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view LockPrelude = R"MSL(
static inline uint aps5_atomic_lock_slot(uint hash) { return hash ^ (hash >> 16u); }

static inline uint aps5_qword_lock_slot(ulong guest)
{
    const ulong qword = guest >> 3u;
    return aps5_atomic_lock_slot((uint(qword) * 0x9e3779b1u) ^ (uint(qword >> 32u) * 0x85ebca77u));
}

template <typename T>
static inline bool aps5_atomic_lock_take(T lock)
{
    uint free = 0u;
    return atomic_compare_exchange_weak_explicit(lock, &free, 1u, memory_order_relaxed, memory_order_relaxed);
}

)MSL";

constexpr std::string_view Prelude = R"MSL(
static inline ulong aps5_wide_flush(ulong value, bool enabled)
{
    return enabled && (value & 0x7ffffffffffffffful) < 0x0010000000000000ul ? (value & 0x8000000000000000ul) : value;
}

static inline bool aps5_wide_nan(ulong value)
{
    return (value & 0x7ffffffffffffffful) > 0x7ff0000000000000ul;
}

static inline bool aps5_wide_equal(ulong left, ulong right)
{
    return (left == right && !aps5_wide_nan(left)) || ((left | right) & 0x7ffffffffffffffful) == 0ul;
}

static inline ulong aps5_wide_order(ulong value)
{
    return (value & 0x8000000000000000ul) != 0ul ? ~value : (value | 0x8000000000000000ul);
}

static inline ulong aps5_wide_pick(ulong old, ulong source, bool maxValue, bool flush)
{
    constexpr ulong quiet = 0x0008000000000000ul;
    old = aps5_wide_flush(old, flush);
    source = aps5_wide_flush(source, flush);
    const bool better = maxValue ? aps5_wide_order(source) > aps5_wide_order(old) : aps5_wide_order(source) < aps5_wide_order(old);
    ulong result = better ? source : old;
    result = aps5_wide_nan(old) ? source : result;
    result = aps5_wide_nan(source) ? old : result;
    result = aps5_wide_nan(source) && aps5_wide_nan(old) ? source : result;
    result = aps5_wide_nan(old) && (old & quiet) == 0ul ? (old | quiet) : result;
    return aps5_wide_nan(source) && (source & quiet) == 0ul ? (source | quiet) : result;
}

struct aps5_wide_swap { static ulong next(ulong, ulong value, ulong) { return value; } };
struct aps5_wide_cmpswap { static ulong next(ulong old, ulong value, ulong comparator) { return old == comparator ? value : old; } };
struct aps5_wide_add { static ulong next(ulong old, ulong value, ulong) { return old + value; } };
struct aps5_wide_sub { static ulong next(ulong old, ulong value, ulong) { return old - value; } };
struct aps5_wide_rsub { static ulong next(ulong old, ulong value, ulong) { return value - old; } };
struct aps5_wide_smin { static ulong next(ulong old, ulong value, ulong) { return as_type<long>(value) < as_type<long>(old) ? value : old; } };
struct aps5_wide_umin { static ulong next(ulong old, ulong value, ulong) { return value < old ? value : old; } };
struct aps5_wide_smax { static ulong next(ulong old, ulong value, ulong) { return as_type<long>(value) > as_type<long>(old) ? value : old; } };
struct aps5_wide_umax { static ulong next(ulong old, ulong value, ulong) { return value > old ? value : old; } };
struct aps5_wide_and { static ulong next(ulong old, ulong value, ulong) { return old & value; } };
struct aps5_wide_or { static ulong next(ulong old, ulong value, ulong) { return old | value; } };
struct aps5_wide_xor { static ulong next(ulong old, ulong value, ulong) { return old ^ value; } };
struct aps5_wide_inc { static ulong next(ulong old, ulong value, ulong) { return old >= value ? 0ul : old + 1ul; } };
struct aps5_wide_dec { static ulong next(ulong old, ulong value, ulong) { return (old == 0ul || old > value) ? value : old - 1ul; } };
struct aps5_wide_mskor { static ulong next(ulong old, ulong value, ulong mask) { return (old & ~mask) | value; } };

template <bool Maximum, bool Flush>
struct aps5_wide_fminmax { static ulong next(ulong old, ulong value, ulong) { return aps5_wide_pick(old, value, Maximum, Flush); } };

template <bool Flush>
struct aps5_wide_fcmpswap { static ulong next(ulong old, ulong value, ulong comparator) { return aps5_wide_equal(aps5_wide_flush(old, Flush), aps5_wide_flush(comparator, Flush)) ? value : old; } };

template <typename Operation, typename T>
static inline uint2 aps5_wide_words(T low, T high, uint2 value, uint2 comparator)
{
    const uint2 old = uint2(atomic_load_explicit(low, memory_order_relaxed), atomic_load_explicit(high, memory_order_relaxed));
    const uint2 next = as_type<uint2>(Operation::next(as_type<ulong>(old), as_type<ulong>(value), as_type<ulong>(comparator)));
    atomic_store_explicit(low, next.x, memory_order_relaxed);
    atomic_store_explicit(high, next.y, memory_order_relaxed);
    return old;
}

template <typename Operation>
static inline uint2 aps5_wide_words(thread uint* low, thread uint* high, uint2 value, uint2 comparator)
{
    const uint2 old = uint2(*low, *high);
    const uint2 next = as_type<uint2>(Operation::next(as_type<ulong>(old), as_type<ulong>(value), as_type<ulong>(comparator)));
    *low = next.x;
    *high = next.y;
    return old;
}

template <typename Operation, typename T, typename... C>
static inline uint2 aps5_wide_texel(T image, device atomic_uint* lock, uint2 value, uint2 comparator, C... at)
{
    image.fence();
    const uint2 old = image.read(at...).xy;
    const uint held = atomic_load_explicit(lock, memory_order_relaxed);
    const uint2 next = as_type<uint2>(Operation::next(as_type<ulong>(old), as_type<ulong>(value), as_type<ulong>(comparator))) | (old & (held - 1u));
    image.write(next.xyxy, at...);
    return old;
}

)MSL";

std::string Operation(IrOpcode opcode, bool flushDenormals) {
    const std::string flush = flushDenormals ? "true" : "false";
    switch (opcode) {
    case IrOpcode::BufferAtomicSwap64:
    case IrOpcode::AddressAtomicSwap64:
    case IrOpcode::ImageAtomicSwap64:
    case IrOpcode::SharedAtomicSwap64: return "aps5_wide_swap";
    case IrOpcode::BufferAtomicCmpSwap64:
    case IrOpcode::AddressAtomicCmpSwap64:
    case IrOpcode::ImageAtomicCmpSwap64:
    case IrOpcode::SharedAtomicCmpst64: return "aps5_wide_cmpswap";
    case IrOpcode::BufferAtomicIAdd64:
    case IrOpcode::AddressAtomicIAdd64:
    case IrOpcode::ImageAtomicIAdd64:
    case IrOpcode::SharedAtomicIAdd64: return "aps5_wide_add";
    case IrOpcode::BufferAtomicISub64:
    case IrOpcode::AddressAtomicISub64:
    case IrOpcode::ImageAtomicISub64:
    case IrOpcode::SharedAtomicISub64: return "aps5_wide_sub";
    case IrOpcode::SharedAtomicRsub64: return "aps5_wide_rsub";
    case IrOpcode::BufferAtomicSMin64:
    case IrOpcode::AddressAtomicSMin64:
    case IrOpcode::ImageAtomicSMin64:
    case IrOpcode::SharedAtomicSMin64: return "aps5_wide_smin";
    case IrOpcode::BufferAtomicUMin64:
    case IrOpcode::AddressAtomicUMin64:
    case IrOpcode::ImageAtomicUMin64:
    case IrOpcode::SharedAtomicUMin64: return "aps5_wide_umin";
    case IrOpcode::BufferAtomicSMax64:
    case IrOpcode::AddressAtomicSMax64:
    case IrOpcode::ImageAtomicSMax64:
    case IrOpcode::SharedAtomicSMax64: return "aps5_wide_smax";
    case IrOpcode::BufferAtomicUMax64:
    case IrOpcode::AddressAtomicUMax64:
    case IrOpcode::ImageAtomicUMax64:
    case IrOpcode::SharedAtomicUMax64: return "aps5_wide_umax";
    case IrOpcode::BufferAtomicAnd64:
    case IrOpcode::AddressAtomicAnd64:
    case IrOpcode::ImageAtomicAnd64:
    case IrOpcode::SharedAtomicAnd64: return "aps5_wide_and";
    case IrOpcode::BufferAtomicOr64:
    case IrOpcode::AddressAtomicOr64:
    case IrOpcode::ImageAtomicOr64:
    case IrOpcode::SharedAtomicOr64: return "aps5_wide_or";
    case IrOpcode::BufferAtomicXor64:
    case IrOpcode::AddressAtomicXor64:
    case IrOpcode::ImageAtomicXor64:
    case IrOpcode::SharedAtomicXor64: return "aps5_wide_xor";
    case IrOpcode::BufferAtomicInc64:
    case IrOpcode::AddressAtomicInc64:
    case IrOpcode::ImageAtomicInc64:
    case IrOpcode::SharedAtomicInc64: return "aps5_wide_inc";
    case IrOpcode::BufferAtomicDec64:
    case IrOpcode::AddressAtomicDec64:
    case IrOpcode::ImageAtomicDec64:
    case IrOpcode::SharedAtomicDec64: return "aps5_wide_dec";
    case IrOpcode::BufferAtomicFMin64:
    case IrOpcode::AddressAtomicFMin64:
    case IrOpcode::SharedAtomicFMin64: return "aps5_wide_fminmax<false, " + flush + ">";
    case IrOpcode::BufferAtomicFMax64:
    case IrOpcode::AddressAtomicFMax64:
    case IrOpcode::SharedAtomicFMax64: return "aps5_wide_fminmax<true, " + flush + ">";
    case IrOpcode::BufferAtomicFCmpSwap64:
    case IrOpcode::AddressAtomicFCmpSwap64:
    case IrOpcode::SharedAtomicCmpstF64: return "aps5_wide_fcmpswap<" + flush + ">";
    case IrOpcode::SharedAtomicMskor64: return "aps5_wide_mskor";
    default: return {};
    }
}

std::string Call(IrOpcode opcode, const char* function, const std::string& target, const MslAtomic64Operands& operands) {
    const auto operation = Operation(opcode, operands.flushDenormals);
    if (operation.empty()) throw std::runtime_error("MSL emitter: the opcode is not a 64-bit atomic");
    if (IsMslCompareSwap64(opcode) == operands.comparator.empty()) throw std::runtime_error("MSL emitter: a 64-bit atomic has the wrong number of operands");
    return std::string(function) + "<" + operation + ">(" + target + ", " + operands.value + ", " + (operands.comparator.empty() ? std::string("uint2(0u)") : operands.comparator);
}

}

bool IsMslAtomic64(IrOpcode opcode) {
    return !Operation(opcode, false).empty();
}

bool IsMslCompareSwap64(IrOpcode opcode) {
    switch (opcode) {
    case IrOpcode::BufferAtomicCmpSwap64:
    case IrOpcode::BufferAtomicFCmpSwap64:
    case IrOpcode::AddressAtomicCmpSwap64:
    case IrOpcode::AddressAtomicFCmpSwap64:
    case IrOpcode::ImageAtomicCmpSwap64:
    case IrOpcode::SharedAtomicCmpst64:
    case IrOpcode::SharedAtomicCmpstF64:
    case IrOpcode::SharedAtomicMskor64: return true;
    default: return false;
    }
}

std::string_view MslAtomicLockPrelude() {
    return LockPrelude;
}

std::string_view MslAtomic64Prelude() {
    return Prelude;
}

std::string MslAtomic64Words(IrOpcode opcode, const std::string& low, const std::string& high, const MslAtomic64Operands& operands) {
    return Call(opcode, "aps5_wide_words", low + ", " + high, operands) + ")";
}

std::string MslAtomic64Texel(IrOpcode opcode, const std::string& texture, const std::string& coordinate, const std::string& lock, const MslAtomic64Operands& operands) {
    return Call(opcode, "aps5_wide_texel", texture + ", " + lock, operands) + ", " + coordinate + ")";
}

}
