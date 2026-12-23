#ifndef APS5_SPEC_0
#define APS5_SPEC_0 4u
#endif
#define ELEMENT_BYTES APS5_SPEC_0

#if READ_DEPTH
using Samples = texture2d_ms_array<float, access::read>;
#else
using Samples = texture2d_ms_array<uint, access::read>;
#endif

inline uint4 loadElement(constant Samples& source, constant uint* aps5_push, uint index) {
    const uint width = PUSH_UINT(0);
    const uint height = PUSH_UINT(1);
    const uint fragments = PUSH_UINT(3);
    const uint element = PUSH_UINT(4) + index;
    const uint pixel = element / fragments;
    return as_type<uint4>(source.read(uint2(pixel % width, (pixel / width) % height), pixel / (width * height), element % fragments));
}

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    device uint* destination = SET_BUFFER(uint, 0, 0);
    constant Samples& source = SET_TEXTURE(Samples, 0, 1);
    const uint elements = PUSH_UINT(5);
    const uint index = position.y * PUSH_UINT(6) + position.x;
#if APS5_SPEC_0 < 4
    const uint packedElements = 4u / ELEMENT_BYTES;
    if (index >= elements / packedElements + uint(elements % packedElements != 0u)) return;
    const uint first = index * packedElements;
    const uint bits = ELEMENT_BYTES == 1u ? 0xffu : 0xffffu;
    uint value = 0u;
    uint mask = 0u;
    for (uint slot = 0u; slot < packedElements && first + slot < elements; ++slot) {
        const uint shift = slot * ELEMENT_BYTES * 8u;
        value |= (loadElement(source, aps5_push, first + slot).x & bits) << shift;
        mask |= bits << shift;
    }
    if (mask != 0xffffffffu) value |= destination[index] & ~mask;
    destination[index] = value;
#else
    if (index >= elements) return;
    const uint4 value = loadElement(source, aps5_push, index);
    for (uint component = 0u; component < ELEMENT_BYTES / 4u; ++component) destination[index * (ELEMENT_BYTES / 4u) + component] = value[component];
#endif
}
