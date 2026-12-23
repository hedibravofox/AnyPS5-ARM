uint3 expand565(uint color) {
    const uint3 bits = (uint3(color) >> uint3(11u, 5u, 0u)) & uint3(31u, 63u, 31u);
    return (bits << uint3(3u, 2u, 3u)) | (bits >> uint3(2u, 4u, 2u));
}

uint opaqueRgba(uint3 color) {
    return color.r | (color.g << 8u) | (color.b << 16u) | 0xff000000u;
}

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const device uint* source = SET_BUFFER(const uint, 0, 0);
    device uint* destination = SET_BUFFER(uint, 0, 1);
    const uint sourceBase = PUSH_UINT(0);
    const uint destinationBase = PUSH_UINT(1);
    const uint width = PUSH_UINT(2);
    const uint pitchBlocks = PUSH_UINT(3);
    const uint2 block = position.xy;
    if (block.x >= width) return;
    const uint encoded = sourceBase / 4u + (block.y * pitchBlocks + block.x) * 2u;
    const uint endpoints = source[encoded];
    const uint selectors = source[encoded + 1u];
    const uint first = endpoints & 0xffffu;
    const uint second = endpoints >> 16u;
    const uint3 a = expand565(first);
    const uint3 b = expand565(second);
    const bool fourColors = first > second;
    const uint palette[4] = {
        opaqueRgba(a),
        opaqueRgba(b),
        opaqueRgba(fourColors ? (43u * a + 21u * b + 32u) >> 6u : (a + b + 1u) >> 1u),
        fourColors ? opaqueRgba((21u * a + 43u * b + 32u) >> 6u) : 0u,
    };
    const uint pitch = pitchBlocks * 4u;
    const uint start = destinationBase / 4u + block.y * 4u * pitch + block.x * 4u;
    for (uint y = 0u; y < 4u; ++y) {
        for (uint x = 0u; x < 4u; ++x) {
            const uint selector = (selectors >> ((4u * y + x) * 2u)) & 3u;
            destination[start + y * pitch + x] = palette[selector];
        }
    }
}
