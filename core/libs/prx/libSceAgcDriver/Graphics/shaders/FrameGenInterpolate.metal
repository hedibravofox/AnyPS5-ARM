kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const int2 texel = int2(position.xy);
    if (any(texel >= PUSH_INT2(0))) return;
    const float2 size = float2(PUSH_INT2(0));
    const float t = PUSH_FLOAT(8);
    const float2 pixel = float2(texel) + 0.5f;
    const float2 at = pixel / size;
    const texture2d<float> motions = FRAME_INPUT(2);
    const float2 motion = texelAt(motions, min(texel / PUSH_INT(2), int2(motions.get_width(), motions.get_height()) - 1)).rg;
    const float4 before = FRAME_INPUT(0).sample(FRAME_SAMPLER(0), (pixel - t * motion) / size, level(0.0f));
    const float4 after = FRAME_INPUT(1).sample(FRAME_SAMPLER(1), (pixel + (1.0f - t) * motion) / size, level(0.0f));
    const float4 moved = mix(before, after, t);
    const float4 stillBefore = FRAME_INPUT(0).sample(FRAME_SAMPLER(0), at, level(0.0f));
    const float4 stillAfter = FRAME_INPUT(1).sample(FRAME_SAMPLER(1), at, level(0.0f));
    const float4 still = mix(stillBefore, stillAfter, t);
    const float movedError = abs(luma(before.rgb) - luma(after.rgb));
    const float stillError = abs(luma(stillBefore.rgb) - luma(stillAfter.rgb));
    const float trust = stillError / (stillError + movedError + 1e-4f);
    FRAME_OUTPUT.write(float4(mix(still, moved, trust).rgb, 1.0f), position.xy);
}
