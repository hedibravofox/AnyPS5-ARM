kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const int2 block = int2(position.xy);
    if (any(block >= PUSH_INT2(0))) return;
    const int size = PUSH_INT(4);
    const int radius = PUSH_INT(5);
    BestMotion best{FRAME_INPUT(0), FRAME_INPUT(1), block * size, size, PUSH_INT2(2) - 1, 0.004f * float(size * size), int2(0), 0.0f};
    best.start();
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) best.consider(int2(x, y));
    }
    FRAME_OUTPUT.write(float4(float2(best.motion), 0.0f, 0.0f), position.xy);
}
