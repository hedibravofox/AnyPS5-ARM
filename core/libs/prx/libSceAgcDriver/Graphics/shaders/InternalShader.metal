#include <metal_stdlib>
using namespace metal;

#define SET_PARAMETER(set) constant ulong* aps5_set##set [[buffer(set)]]
#define PUSH_PARAMETER constant uint* aps5_push [[buffer(8)]]
#define SET_BUFFER(type, set, binding) (reinterpret_cast<device type*>(aps5_set##set[APS5_SLOT_##set##_##binding]))
#define PUSH_UINT(dword) (aps5_push[dword])
#define PUSH_ADDRESS(type, dword) (reinterpret_cast<device type*>(as_type<ulong>(uint2(aps5_push[dword], aps5_push[(dword) + 1]))))

inline uint addWithCarry(uint a, uint b, thread uint& carry) {
    const uint sum = a + b;
    carry = uint(sum < a);
    return sum;
}

#define PUSH_FLOAT(dword) (as_type<float>(aps5_push[dword]))
#define PUSH_FLOAT2(dword) (float2(PUSH_FLOAT(dword), PUSH_FLOAT((dword) + 1)))
#define PUSH_FLOAT4(dword) (float4(PUSH_FLOAT2(dword), PUSH_FLOAT2((dword) + 2)))
#define VERTEX_POSITION float4 position [[position, invariant]]

inline float4 vertexPosition(float4 position) {
#if APS5_MSL_CLIP_NEGATIVE_ONE_TO_ONE
    position.z = (position.z + position.w) * 0.5f;
#endif
    position.y = -position.y;
    return position;
}

template<typename T> struct ResourceSlot {
    T resource [[id(0)]];
};

#define SET_TEXTURE(type, set, binding) (reinterpret_cast<constant ResourceSlot<type>*>(&aps5_set##set[APS5_SLOT_##set##_##binding])->resource)
#define SET_COMBINED_SAMPLER(set, binding) (reinterpret_cast<constant ResourceSlot<sampler>*>(&aps5_set##set[APS5_SLOT_##set##_##binding + 1])->resource)
#define PUSH_UINT2(dword) (uint2(aps5_push[dword], aps5_push[(dword) + 1]))
#define PUSH_UINT4(dword) (uint4(PUSH_UINT2(dword), PUSH_UINT2((dword) + 2)))
#define PUSH_INT(dword) (int(aps5_push[dword]))
#define PUSH_INT2(dword) (int2(PUSH_UINT2(dword)))

inline uint atomicOr(device uint* word, uint value) {
    return atomic_fetch_or_explicit(reinterpret_cast<device atomic_uint*>(word), value, memory_order_relaxed);
}

inline uint atomicAnd(device uint* word, uint value) {
    return atomic_fetch_and_explicit(reinterpret_cast<device atomic_uint*>(word), value, memory_order_relaxed);
}

inline uint atomicAdd(device uint* word, uint value) {
    return atomic_fetch_add_explicit(reinterpret_cast<device atomic_uint*>(word), value, memory_order_relaxed);
}

inline uint atomicCompareExchange(device uint* word, uint expected, uint desired) {
    uint found;
    do {
        found = expected;
    } while (!atomic_compare_exchange_weak_explicit(reinterpret_cast<device atomic_uint*>(word), &found, desired, memory_order_relaxed, memory_order_relaxed) && found == expected);
    return found;
}
