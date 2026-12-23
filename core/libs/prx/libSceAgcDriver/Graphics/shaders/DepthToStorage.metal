kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    if (any(position.xy >= PUSH_UINT2(2))) return;
    const uint2 at = PUSH_UINT2(0) + position.xy;
    using Texels = texture2d<uint, access::write>;
    SET_TEXTURE(Texels, 0, 1).write(uint4(as_type<uint>(SET_TEXTURE(texture2d<float>, 0, 0).read(at, 0).r)), at);
}
