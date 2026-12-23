#ifndef APS5_SPEC_0
#define APS5_SPEC_0 4u
#endif
#ifndef APS5_SPEC_1
#define APS5_SPEC_1 256u
#endif
#ifndef APS5_SPEC_2
#define APS5_SPEC_2 0u
#endif
#ifndef APS5_SPEC_3
#define APS5_SPEC_3 0u
#endif
#ifndef APS5_SPEC_4
#define APS5_SPEC_4 0u
#endif
#ifndef APS5_SPEC_5
#define APS5_SPEC_5 0u
#endif
#ifndef APS5_SPEC_6
#define APS5_SPEC_6 0u
#endif
#ifndef APS5_SPEC_7
#define APS5_SPEC_7 0u
#endif
#ifndef APS5_SPEC_8
#define APS5_SPEC_8 0u
#endif
#ifndef APS5_SPEC_9
#define APS5_SPEC_9 0u
#endif
#ifndef APS5_SPEC_10
#define APS5_SPEC_10 0u
#endif
#ifndef APS5_SPEC_11
#define APS5_SPEC_11 0u
#endif
#ifndef APS5_SPEC_12
#define APS5_SPEC_12 0u
#endif
#ifndef APS5_SPEC_13
#define APS5_SPEC_13 0u
#endif
#ifndef APS5_SPEC_14
#define APS5_SPEC_14 0u
#endif
#ifndef APS5_SPEC_15
#define APS5_SPEC_15 0u
#endif
#ifndef APS5_SPEC_16
#define APS5_SPEC_16 0u
#endif
#ifndef APS5_SPEC_17
#define APS5_SPEC_17 0u
#endif
#ifndef APS5_SPEC_18
#define APS5_SPEC_18 0u
#endif
#ifndef APS5_SPEC_19
#define APS5_SPEC_19 0u
#endif
#ifndef APS5_SPEC_20
#define APS5_SPEC_20 0u
#endif
#ifndef APS5_SPEC_21
#define APS5_SPEC_21 0u
#endif
#ifndef APS5_SPEC_22
#define APS5_SPEC_22 0u
#endif
#ifndef APS5_SPEC_23
#define APS5_SPEC_23 0u
#endif
#ifndef APS5_SPEC_24
#define APS5_SPEC_24 0u
#endif
#ifndef APS5_SPEC_25
#define APS5_SPEC_25 0u
#endif

#define ELEMENT_BYTES APS5_SPEC_0
#define BLOCK_BYTES APS5_SPEC_1
#define TILE_FAMILY APS5_SPEC_2
#define RETILE APS5_SPEC_3
#define EQ0 APS5_SPEC_4
#define EQ1 APS5_SPEC_5
#define EQ2 APS5_SPEC_6
#define EQ3 APS5_SPEC_7
#define EQ4 APS5_SPEC_8
#define EQ5 APS5_SPEC_9
#define EQ6 APS5_SPEC_10
#define EQ7 APS5_SPEC_11
#define EQ8 APS5_SPEC_12
#define EQ9 APS5_SPEC_13
#define EQ10 APS5_SPEC_14
#define EQ11 APS5_SPEC_15
#define EQ12 APS5_SPEC_16
#define EQ13 APS5_SPEC_17
#define EQ14 APS5_SPEC_18
#define EQ15 APS5_SPEC_19
#define BLOCK_WIDTH APS5_SPEC_20
#define BLOCK_HEIGHT APS5_SPEC_21
#define SPLIT0 APS5_SPEC_22
#define SPLIT1 APS5_SPEC_23
#define SPLIT2 APS5_SPEC_24
#define SPLIT3 APS5_SPEC_25

#if LINEAR_IMAGE && (APS5_SPEC_3 != 0 || WORD_GROUPS)
using LinearImage = texture2d<uint, access::read>;
#elif LINEAR_IMAGE
using LinearImage = texture2d<uint, access::write>;
#endif

#if LINEAR_IMAGE
#define RESOURCES_PARAMETER device uint* tiled, constant LinearImage& texels
#define RESOURCES tiled, texels
#else
#define RESOURCES_PARAMETER device const uint* input, device uint* output
#define RESOURCES input, output
#endif

inline uint singleBlockSource(constant uint* aps5_push, uint source) {
    const uint phase = PUSH_UINT(19);
    return phase == 0xffffffffu ? source : source - ((source + phase) & 255u);
}

inline uint equationBit(constant uint* aps5_push, uint mask, uint2 p) {
    return popcount((p.x & (mask & 0xfffu)) ^ ((p.y << 12u) & (mask & 0xfff000u)) ^ ((PUSH_UINT(10) << 24u) & (mask & 0xff000000u))) & 1u;
}

inline uint equationOffset(constant uint* aps5_push, uint2 p) {
    const uint equations[16] = {EQ0, EQ1, EQ2, EQ3, EQ4, EQ5, EQ6, EQ7, EQ8, EQ9, EQ10, EQ11, EQ12, EQ13, EQ14, EQ15};
    uint offset = 0u;
    for (uint bit = 0u; bit < 16u; ++bit) offset |= equationBit(aps5_push, equations[bit], p) << bit;
    return offset;
}

inline uint standardOffset(uint x, uint y) {
    switch (ELEMENT_BYTES) {
    case 1u:
        return ((y << 4) & 0x1f0u) ^ ((y << 5) & 0x400u) ^ (x & 0x00fu) ^
               ((x << 5) & 0x200u) ^ ((x << 6) & 0x800u);
    case 2u:
        return ((y << 4) & 0x070u) ^ ((y << 5) & 0x100u) ^ ((y << 6) & 0x400u) ^
               ((x << 1) & 0x00eu) ^ ((x << 4) & 0x080u) ^
               ((x << 5) & 0x200u) ^ ((x << 6) & 0x800u);
    case 4u:
        return ((y << 4) & 0x070u) ^ ((y << 5) & 0x100u) ^ ((y << 6) & 0x400u) ^
               ((x << 2) & 0x00cu) ^ ((x << 5) & 0x080u) ^
               ((x << 6) & 0x200u) ^ ((x << 7) & 0x800u);
    case 8u:
        return ((y << 4) & 0x030u) ^ ((y << 6) & 0x100u) ^ ((y << 7) & 0x400u) ^
               ((x << 3) & 0x008u) ^ ((x << 5) & 0x0c0u) ^
               ((x << 6) & 0x200u) ^ ((x << 7) & 0x800u);
    default:
        return ((y << 4) & 0x030u) ^ ((y << 6) & 0x100u) ^ ((y << 7) & 0x400u) ^
               ((x << 6) & 0x0c0u) ^ ((x << 7) & 0x200u) ^ ((x << 8) & 0x800u);
    }
}

inline uint standard64Extra(uint x, uint y) {
    switch (ELEMENT_BYTES) {
    case 1u:
        return ((x << 7) & 0x2000u) ^ ((x << 8) & 0x8000u) ^
               ((y << 6) & 0x1000u) ^ ((y << 7) & 0x4000u);
    case 2u:
        return ((x << 7) & 0x2000u) ^ ((x << 8) & 0x8000u) ^
               ((y << 7) & 0x1000u) ^ ((y << 8) & 0x4000u);
    case 4u:
        return ((x << 8) & 0x2000u) ^ ((x << 9) & 0x8000u) ^
               ((y << 7) & 0x1000u) ^ ((y << 8) & 0x4000u);
    case 8u:
        return ((x << 8) & 0x2000u) ^ ((x << 9) & 0x8000u) ^
               ((y << 8) & 0x1000u) ^ ((y << 9) & 0x4000u);
    default:
        return ((x << 9) & 0x2000u) ^ ((x << 10) & 0x8000u) ^
               ((y << 8) & 0x1000u) ^ ((y << 9) & 0x4000u);
    }
}

inline uint blockOffset(constant uint* aps5_push, uint2 p) {
    if (TILE_FAMILY == 2u) return equationOffset(aps5_push, p) ^ PUSH_UINT(17);
    uint offset = standardOffset(p.x, p.y);
    if (BLOCK_BYTES > 4096u) offset ^= standard64Extra(p.x, p.y);
    return offset & (BLOCK_BYTES - 1u);
}

inline uint2 blockExtent() {
    if (BLOCK_WIDTH != 0u) return uint2(BLOCK_WIDTH, BLOCK_HEIGHT);
    const uint wide = BLOCK_BYTES <= 256u ? 16u : BLOCK_BYTES <= 4096u ? 64u : 256u;
    const uint width = ELEMENT_BYTES <= 2u ? wide : ELEMENT_BYTES <= 8u ? wide / 2u : wide / 4u;
    return uint2(width, BLOCK_BYTES / (width * ELEMENT_BYTES));
}

inline uint narrowMask() {
    return ELEMENT_BYTES == 1u ? 0xffu : 0xffffu;
}

inline uint narrowElement(uint word, uint address) {
    return (word >> ((address & 3u) * 8u)) & narrowMask();
}

inline void storeNarrow(device uint* words, uint address, uint value) {
    const uint shift = (address & 3u) * 8u;
    atomicAnd(words + (address >> 2u), ~(narrowMask() << shift));
    atomicOr(words + (address >> 2u), value << shift);
}

#if LINEAR_IMAGE
inline void moveElement(RESOURCES_PARAMETER, uint2 p, uint source, uint destination) {
#if APS5_SPEC_3 != 0 || WORD_GROUPS
    const uint4 value = texels.read(p);
    if (ELEMENT_BYTES < 4u) {
        storeNarrow(tiled, destination, value.x & narrowMask());
        return;
    }
    for (uint component = 0u; component < ELEMENT_BYTES / 4u; ++component) tiled[(destination >> 2u) + component] = value[component];
#else
    uint4 value = uint4(0u);
    if (ELEMENT_BYTES < 4u) value.x = narrowElement(tiled[source >> 2u], source);
    else for (uint component = 0u; component < ELEMENT_BYTES / 4u; ++component) value[component] = tiled[(source >> 2u) + component];
    texels.write(value, p);
#endif
}
#else
inline void moveElement(RESOURCES_PARAMETER, uint2, uint source, uint destination) {
    if (ELEMENT_BYTES < 4u) {
        storeNarrow(output, destination, narrowElement(input[source >> 2u], source));
        return;
    }
    for (uint component = 0u; component < ELEMENT_BYTES / 4u; ++component) output[(destination >> 2u) + component] = input[(source >> 2u) + component];
}
#endif

inline bool locate(constant uint* aps5_push, uint2 p, thread uint& source, thread uint& destination) {
    const uint rangeBegin = PUSH_UINT(11);
    const uint rangeEnd = PUSH_UINT(12);
    const uint tiledBase = PUSH_UINT(13);
    const uint linearOffset = p.y * PUSH_UINT(4) + p.x * ELEMENT_BYTES;
    uint tiledOffset = linearOffset;
    if (TILE_FAMILY != 0u) {
        uint2 swizzle = p;
        uint2 block = uint2(0u);
        if (PUSH_UINT(6) != 0u) swizzle += PUSH_UINT2(7);
        else block = p / blockExtent();
        tiledOffset = (block.y * PUSH_UINT(5) + block.x) * BLOCK_BYTES + blockOffset(aps5_push, swizzle);
        if (SPLIT0 != 0u) tiledOffset += (equationBit(aps5_push, SPLIT0, p) | (equationBit(aps5_push, SPLIT1, p) << 1u) | (equationBit(aps5_push, SPLIT2, p) << 2u) | (equationBit(aps5_push, SPLIT3, p) << 3u)) * PUSH_UINT(18);
    }
    if (tiledOffset < rangeBegin || tiledOffset >= rangeEnd) return false;
#if LINEAR_IMAGE
    source = PUSH_UINT(0) + tiledOffset - tiledBase;
    destination = PUSH_UINT(1) + tiledOffset - tiledBase;
#else
    const uint2 offsets = uint2(tiledOffset - tiledBase, linearOffset - PUSH_UINT(14));
    source = PUSH_UINT(0) + (RETILE != 0u ? offsets.y : offsets.x);
    destination = PUSH_UINT(1) + (RETILE != 0u ? offsets.x : offsets.y);
#endif
    source = singleBlockSource(aps5_push, source);
    return true;
}

#if LINEAR_IMAGE
#define BIND_RESOURCES device uint* tiled = SET_BUFFER(uint, 0, 0); constant LinearImage& texels = SET_TEXTURE(LinearImage, 0, 1)
#else
#define BIND_RESOURCES device const uint* input = SET_BUFFER(uint, 0, 0); device uint* output = SET_BUFFER(uint, 0, 1)
#endif

#if WORD_GROUPS
kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]], uint lane [[thread_index_in_threadgroup]]) {
    threadgroup atomic_uint groupWords[32];
    threadgroup atomic_uint groupLanes[32];
    threadgroup uint groupDestinations[64];
    BIND_RESOURCES;
    const uint2 p = position.xy + PUSH_UINT2(15);
    const uint count = 4u / ELEMENT_BYTES;
    const uint slot = lane / count;
    const uint index = lane % count;
    uint source = 0u;
    uint destination = 0u;
    const bool valid = all(p < PUSH_UINT2(2)) && locate(aps5_push, p, source, destination);
    if (index == 0u) {
        atomic_store_explicit(&groupWords[slot], 0u, memory_order_relaxed);
        atomic_store_explicit(&groupLanes[slot], 0u, memory_order_relaxed);
    }
    groupDestinations[lane] = destination;
    threadgroup_barrier(mem_flags::mem_threadgroup);
    if (valid) {
#if LINEAR_IMAGE
        const uint value = texels.read(p).x & narrowMask();
#else
        const uint value = narrowElement(input[source >> 2u], source);
#endif
        atomic_fetch_or_explicit(&groupWords[slot], value << (index * ELEMENT_BYTES * 8u), memory_order_relaxed);
        atomic_fetch_or_explicit(&groupLanes[slot], 1u << index, memory_order_relaxed);
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    const uint first = groupDestinations[slot * count];
    bool whole = atomic_load_explicit(&groupLanes[slot], memory_order_relaxed) == (1u << count) - 1u && (first & 3u) == 0u;
    for (uint i = 1u; i < count; ++i) whole = whole && groupDestinations[slot * count + i] == first + i * ELEMENT_BYTES;
    if (!whole) {
        if (valid) moveElement(RESOURCES, p, source, destination);
        return;
    }
    if (index != 0u) return;
#if LINEAR_IMAGE
    tiled[first >> 2u] = atomic_load_explicit(&groupWords[slot], memory_order_relaxed);
#else
    output[first >> 2u] = atomic_load_explicit(&groupWords[slot], memory_order_relaxed);
#endif
}
#else
kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    BIND_RESOURCES;
    const uint2 p = position.xy + PUSH_UINT2(15);
    uint source;
    uint destination;
    if (all(p < PUSH_UINT2(2)) && locate(aps5_push, p, source, destination)) moveElement(RESOURCES, p, source, destination);
}
#endif
