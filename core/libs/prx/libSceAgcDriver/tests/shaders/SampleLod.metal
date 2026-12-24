kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER) {
    using Source = texture2d<float>;
    SET_BUFFER(float4, 0, 1)[0] = SET_TEXTURE(Source, 0, 0).sample(SET_COMBINED_SAMPLER(0, 0), PUSH_FLOAT2(2), level(PUSH_FLOAT(0)));
}
