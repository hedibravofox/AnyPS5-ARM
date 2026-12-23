#ifndef APS5_SPEC_0
#define APS5_SPEC_0 4u
#endif
#define ELEMENT_BYTES APS5_SPEC_0

fragment uint4 main0(SET_PARAMETER(0), PUSH_PARAMETER, float4 position [[position]], uint sample [[sample_id]]) {
    device const uint* source = SET_BUFFER(uint, 0, 0);
    const uint2 pixel = uint2(position.xy);
    const uint element = (pixel.y * PUSH_UINT(0) + pixel.x) * PUSH_UINT(1) + sample;
    const uint index = element - PUSH_UINT(2);
    if (element < PUSH_UINT(2) || index >= PUSH_UINT(3)) {
        discard_fragment();
        return uint4(0u);
    }
    const uint address = index * ELEMENT_BYTES;
    uint4 value = uint4(0u);
    if (ELEMENT_BYTES < 4u) value.x = (source[address >> 2u] >> ((address & 3u) * 8u)) & (ELEMENT_BYTES == 1u ? 0xffu : 0xffffu);
    else for (uint component = 0u; component < ELEMENT_BYTES / 4u; ++component) value[component] = source[(address >> 2u) + component];
    return value;
}
