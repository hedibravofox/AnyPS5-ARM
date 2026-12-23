float4 FsrFilter::FsrRcasLoadF(int2 at) { return source.read(uint2(clamp(at, int2(0), size - 1)), 0); }
void FsrFilter::FsrRcasInputF(thread float& r, thread float& g, thread float& b) {}

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const uint2 pixel = position.xy;
    const uint2 size = PUSH_UINT2(4);
    if (any(pixel >= size)) return;
    FsrFilter filter{SET_TEXTURE(texture2d<float>, 0, 0), SET_COMBINED_SAMPLER(0, 0), int2(size)};
    float r, g, b;
    filter.FsrRcasF(r, g, b, pixel, PUSH_UINT4(0));
    using Target = texture2d<float, access::write>;
    SET_TEXTURE(Target, 0, 1).write(float4(r, g, b, 1.0f), pixel);
}
