kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER) {
    using Source = texture2d_array<float>;
    SET_BUFFER(float4, 0, 1)[0] = SET_TEXTURE(Source, 0, 0).read(uint2(0u), uint(PUSH_FLOAT(1)), uint(PUSH_FLOAT(0)));
}
