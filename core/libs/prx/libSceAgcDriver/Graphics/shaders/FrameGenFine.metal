kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const int2 block = int2(position.xy);
    if (any(block >= PUSH_INT2(0))) return;
    const int size = PUSH_INT(4);
    const int radius = PUSH_INT(5);
    const int scale = PUSH_INT(6);
    const texture2d<float> coarseMotion = FRAME_INPUT(2);
    const int2 coarseLast = int2(coarseMotion.get_width(), coarseMotion.get_height()) - 1;
    const int2 coarse = block / PUSH_INT(7);
    BestMotion best{FRAME_INPUT(0), FRAME_INPUT(1), block * size, size, PUSH_INT2(2) - 1, 0.002f * float(size * size), int2(0), 0.0f};
    best.start();
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 cell = clamp(coarse + int2(x, y), int2(0), coarseLast);
            best.consider(int2(round(texelAt(coarseMotion, cell).rg * float(scale))));
        }
    }
    const int2 center = best.motion;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            if (x != 0 || y != 0) best.consider(center + int2(x, y));
        }
    }
    FRAME_OUTPUT.write(float4(float2(best.motion) * PUSH_FLOAT(8), 0.0f, 0.0f), position.xy);
}
