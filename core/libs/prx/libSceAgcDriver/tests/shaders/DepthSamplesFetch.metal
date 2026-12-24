kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 group [[threadgroup_position_in_grid]]) {
    const uint index = PUSH_UINT(0) + group.x;
    const uint pixel = index / FRAGMENTS;
    const uint sample = index % FRAGMENTS;
    const uint2 at(pixel % WIDTH, pixel / WIDTH % HEIGHT);
#if FETCH_DEPTH_STENCIL
    const uint4 stencil = SET_TEXTURE(texture2d_ms<uint>, 0, 2).read(at, sample);
    const uint4 value(as_type<uint>(SET_TEXTURE(texture2d_ms<float>, 0, 0).read(at, sample).x), stencil.x, stencil.y, stencil.w);
#elif FETCH_ARRAY
    const uint4 value = as_type<uint4>(SET_TEXTURE(texture2d_ms_array<float>, 0, 0).read(at, pixel / (WIDTH * HEIGHT), sample));
#elif FETCH_SINGLE_SAMPLE
    const uint4 value = as_type<uint4>(SET_TEXTURE(texture2d<float>, 0, 0).read(at, sample));
#elif FETCH_UINT
    const uint4 value = SET_TEXTURE(texture2d_ms<uint>, 0, 0).read(at, sample);
#else
    const uint4 value = as_type<uint4>(SET_TEXTURE(texture2d_ms<float>, 0, 0).read(at, sample));
#endif
    SET_BUFFER(uint4, 0, 1)[index + 1u] = value;
}
