kernel void main0(SET_PARAMETER(0), uint3 position [[threadgroup_position_in_grid]], uint3 size [[threadgroups_per_grid]]) {
    SET_BUFFER(uint4, 0, 1)[position.y * size.x + position.x] = SET_TEXTURE(texture2d<uint>, 0, 0).read(position.xy, 0);
}
