float4 FsrFilter::FsrEasuRF(float2 at) { return source.gather(nearest, at, int2(0), component::x); }
float4 FsrFilter::FsrEasuGF(float2 at) { return source.gather(nearest, at, int2(0), component::y); }
float4 FsrFilter::FsrEasuBF(float2 at) { return source.gather(nearest, at, int2(0), component::z); }

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const uint2 pixel = position.xy;
    const uint2 size = PUSH_UINT2(16);
    if (any(pixel >= size)) return;
    FsrFilter filter{SET_TEXTURE(texture2d<float>, 0, 0), SET_COMBINED_SAMPLER(0, 0), int2(size)};
    float3 color;
    filter.FsrEasuF(color, pixel, PUSH_UINT4(0), PUSH_UINT4(4), PUSH_UINT4(8), PUSH_UINT4(12));
    using Target = texture2d<float, access::write>;
    SET_TEXTURE(Target, 0, 1).write(float4(color, 1.0f), pixel);
}
