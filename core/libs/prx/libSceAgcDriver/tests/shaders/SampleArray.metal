kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER) {
    using Source = texture2d_array<float>;
    const uint layer = uint(rint(max(PUSH_FLOAT(1), 0.0f)));
    SET_BUFFER(float4, 0, 1)[0] = SET_TEXTURE(Source, 0, 0).sample(SET_COMBINED_SAMPLER(0, 0), float2(0.5f), layer, level(PUSH_FLOAT(0)));
}
