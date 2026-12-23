inline uint scanoutCode(const device uint* thresholds, uint bits) {
    if (bits > 0x7c00u) return 0u;
    uint code = 0u;
    for (uint step = 128u; step != 0u; step >>= 1u) {
        if (code + step <= 255u && thresholds[code + step - 1u] <= bits) code += step;
    }
    return code;
}

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    device uint* tiled = SET_BUFFER(uint, 0, 0);
    device uint* linear = SET_BUFFER(uint, 0, 1);
    const uint width = PUSH_UINT(0);
    const uint blocksPerRow = PUSH_UINT(2);
    const uint mode = PUSH_UINT(3);
    const uint x = position.x;
    const uint y = position.y;
    if (x >= width || y >= PUSH_UINT(1)) return;
    const uint linearIndex = y * width + x;
    uint tiledIndex = linearIndex;
    if ((mode & 4u) != 0u) {
        const uint offset = ((y << 4u) & 0x0070u) ^ ((y << 5u) & 0x0f00u) ^ ((y << 9u) & 0x1000u) ^ ((y << 8u) & 0x4000u)
            ^ ((x << 2u) & 0x000cu) ^ ((x << 5u) & 0x0380u) ^ ((x << 4u) & 0x0400u) ^ ((x << 6u) & 0x0800u) ^ ((x << 9u) & 0xa000u);
        tiledIndex = ((y / 128u) * blocksPerRow + x / 128u) * 16384u + offset / 4u;
    }
    uint pixel;
    if ((mode & 16u) != 0u) {
        uint texel = linearIndex * 2u;
        if ((mode & 4u) != 0u) {
            const uint offset = ((x << 3u) & 0x0008u) ^ ((x << 4u) & 0x0460u) ^ ((x << 5u) & 0x0300u) ^ ((x << 6u) & 0x0800u) ^ ((x << 9u) & 0x8000u) ^ ((x << 10u) & 0x2000u)
                ^ ((y << 4u) & 0x0010u) ^ ((y << 6u) & 0x0080u) ^ ((y << 5u) & 0x0f00u) ^ ((y << 10u) & 0x5000u);
            texel = (((y / 64u) * blocksPerRow + x / 128u) * 65536u + offset) / 4u;
        }
        const uint first = tiled[texel];
        const uint second = tiled[texel + 1u];
        const device uint* color = SET_BUFFER(const uint, 0, 2);
        pixel = scanoutCode(color, first & 0xffffu) | (scanoutCode(color, first >> 16u) << 8u) | (scanoutCode(color, second & 0xffffu) << 16u) | (scanoutCode(color + 255, second >> 16u) << 24u);
    } else {
        pixel = (mode & 1u) != 0u ? linear[linearIndex] : tiled[tiledIndex];
    }
    if ((mode & 32u) != 0u) {
        const float3 encoded = pqTexelToSdr(SET_BUFFER(const float, 0, 3), pixel, (mode & 2u) != 0u, PUSH_FLOAT(4));
        const uint3 codes = uint3(floor(encoded * 255.0f + 0.5f));
        linear[linearIndex] = codes.b | (codes.g << 8u) | (codes.r << 16u) | 0xff000000u;
        return;
    }
    if ((mode & 8u) != 0u) pixel = ((pixel >> 2u) & 0xffu) | (((pixel >> 12u) & 0xffu) << 8u) | (((pixel >> 22u) & 0xffu) << 16u) | 0xff000000u;
    if ((mode & 2u) != 0u) pixel = (pixel & 0xff00ff00u) | ((pixel & 0xffu) << 16u) | ((pixel >> 16u) & 0xffu);
    if ((mode & 1u) != 0u) tiled[tiledIndex] = pixel;
    else linear[linearIndex] = pixel;
}
