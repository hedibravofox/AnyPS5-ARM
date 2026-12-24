#define LAYER PUSH_UINT(0)
#define WIDTH PUSH_UINT(1)
#define HEIGHT PUSH_UINT(2)

#ifdef READ_DEPTH
struct Written {
    float depth [[depth(any)]];
};

fragment Written main0(PUSH_PARAMETER, float4 position [[position]], uint sample [[sample_id]]) {
    const uint2 at = uint2(position.xy);
    const uint element = (at.x + at.y * WIDTH + LAYER * WIDTH * HEIGHT) * PUSH_UINT(3) + sample;
    return {0.125f + float(element + 1u) / 1048576.0f};
}
#else
fragment uint4 main0(PUSH_PARAMETER, float4 position [[position]], uint sample [[sample_id]]) {
    const uint2 at = uint2(position.xy);
    const uint value = at.x + at.y * WIDTH + LAYER * WIDTH * HEIGHT + sample * 31u;
    uint4 color = uint4(0x91352700u ^ value, 0x45219b00u ^ (value * 3u), 0xc7391d00u ^ (value * 5u), 0x6b43e100u ^ (value * 7u));
    if (PUSH_UINT(4) == 1u) color.x &= 255u;
    else if (PUSH_UINT(4) == 2u) color.x &= 65535u;
    return color;
}
#endif
