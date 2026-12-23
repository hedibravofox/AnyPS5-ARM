constant uint xMasks[13] = {0x008u, 0x000u, 0x040u, 0x000u, 0x080u, 0x000u, 0x100u, 0x000u, 0x200u, 0x008u, 0x010u, 0x040u, 0x020u};
constant uint yMasks[13] = {0x000u, 0x010u, 0x000u, 0x040u, 0x000u, 0x080u, 0x000u, 0x100u, 0x000u, 0x008u, 0x010u, 0x020u, 0x040u};

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const uint2 pixel = position.xy;
    if (any(pixel >= PUSH_UINT2(1))) return;
    const uint x = pixel.x & ~7u;
    const uint y = pixel.y & ~7u;
    uint offset = 0u;
    for (uint bit = 0u; bit < 13u; ++bit) offset |= (popcount((x & xMasks[bit]) ^ (y & yMasks[bit])) & 1u) << bit;
    const uint nibble = ((y / 512u) * PUSH_UINT(3) + x / 1024u) * 8192u + offset;
    const uint byteAddress = PUSH_UINT(0) + nibble / 2u;
    const uint code = (SET_BUFFER(const uint, 0, 0)[byteAddress / 4u] >> ((byteAddress % 4u) * 8u + (nibble % 2u) * 4u)) & 0xfu;
    if (code != 0u) return;
    if (PUSH_UINT(6) != 0u) {
        using Target = texture2d<uint, access::write>;
        SET_TEXTURE(Target, 0, 2).write(uint4(PUSH_UINT2(4), 0u, 0u), pixel);
        return;
    }
    if (all((pixel & 7u) == 0u)) atomicOr(SET_BUFFER(uint, 0, 1), 1u);
}
