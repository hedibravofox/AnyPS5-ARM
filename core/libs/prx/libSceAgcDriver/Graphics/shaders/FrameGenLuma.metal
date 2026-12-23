kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const int2 texel = int2(position.xy);
    if (any(texel >= PUSH_INT2(0))) return;
    const int factor = PUSH_INT(4);
    const float2 size = float2(PUSH_INT2(2));
    float sum = 0.0f;
    int taps = 0;
    for (int y = 0; y < factor; y += 2) {
        for (int x = 0; x < factor; x += 2) {
            const float2 at = (float2(texel * factor + int2(x, y)) + 1.0f) / size;
            sum += luma(FRAME_INPUT(0).sample(FRAME_SAMPLER(0), at, level(0.0f)).rgb);
            ++taps;
        }
    }
    FRAME_OUTPUT.write(float4(sum / float(taps)), position.xy);
}
