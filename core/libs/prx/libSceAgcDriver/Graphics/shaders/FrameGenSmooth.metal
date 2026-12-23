kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const int2 texel = int2(position.xy);
    const int2 size = PUSH_INT2(0);
    if (any(texel >= size)) return;
    const float2 own = texelAt(FRAME_INPUT(0), texel).rg;
    float2 sum = float2(0.0f);
    float count = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const float2 other = texelAt(FRAME_INPUT(0), clamp(texel + int2(x, y), int2(0), size - 1)).rg;
            if (distance(other, own) > PUSH_FLOAT(8)) continue;
            sum += other;
            count += 1.0f;
        }
    }
    FRAME_OUTPUT.write(float4(sum / count, 0.0f, 0.0f), position.xy);
}
