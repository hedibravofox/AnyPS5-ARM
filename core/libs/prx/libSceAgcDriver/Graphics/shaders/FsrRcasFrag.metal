float4 FsrFilter::FsrRcasLoadF(int2 at) { return source.read(uint2(clamp(at, int2(0), size - 1)), 0); }
void FsrFilter::FsrRcasInputF(thread float& r, thread float& g, thread float& b) {}

fragment float4 main0(float4 position [[position]], SET_PARAMETER(0), PUSH_PARAMETER) {
    const int2 size = PUSH_INT2(2);
    const int2 pixel = int2(position.xy) - PUSH_INT2(0);
    if (any(pixel < 0) || any(pixel >= size)) return float4(0.0f, 0.0f, 0.0f, 1.0f);
    FsrFilter filter{SET_TEXTURE(texture2d<float>, 0, 0), SET_COMBINED_SAMPLER(0, 0), size};
    uint4 con;
    filter.FsrRcasCon(con, PUSH_FLOAT(4));
    float r, g, b;
    filter.FsrRcasF(r, g, b, uint2(pixel), con);
    return float4(clamp(float3(r, g, b), 0.0f, 1.0f), 1.0f);
}
