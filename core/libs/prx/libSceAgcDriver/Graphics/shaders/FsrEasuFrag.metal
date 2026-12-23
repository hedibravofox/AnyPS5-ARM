float4 FsrFilter::FsrEasuRF(float2 at) { return source.gather(nearest, at, int2(0), component::x); }
float4 FsrFilter::FsrEasuGF(float2 at) { return source.gather(nearest, at, int2(0), component::y); }
float4 FsrFilter::FsrEasuBF(float2 at) { return source.gather(nearest, at, int2(0), component::z); }

fragment float4 main0(float4 position [[position]], SET_PARAMETER(0), PUSH_PARAMETER) {
    const float2 sourceSize = PUSH_FLOAT2(0);
    const float2 outputSize = PUSH_FLOAT2(2);
    FsrFilter filter{SET_TEXTURE(texture2d<float>, 0, 0), SET_COMBINED_SAMPLER(0, 0), int2(outputSize)};
    uint4 con0, con1, con2, con3;
    filter.FsrEasuCon(con0, con1, con2, con3, sourceSize.x, sourceSize.y, sourceSize.x, sourceSize.y, outputSize.x, outputSize.y);
    float3 upscaled;
    filter.FsrEasuF(upscaled, uint2(position.xy), con0, con1, con2, con3);
    return float4(upscaled, 1.0f);
}
