kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    using Source = texture2d_ms<float>;
    const uint2 extent = PUSH_UINT2(0);
    const uint count = PUSH_UINT(2);
    const uint2 at = position.xy;
    if (any(at >= extent)) return;
    for (uint index = 0u; index < count; ++index) {
        const uint4 value = as_type<uint4>(SET_TEXTURE(Source, 0, 0).read(at, index));
#ifdef COLOR
        const uint4 stored = value;
#else
        const uint4 stored = uint4(value.x, 0u, 0u, 0u);
#endif
        SET_BUFFER(uint4, 0, 2)[(at.y * extent.x + at.x) * count + index] = stored;
    }
}
