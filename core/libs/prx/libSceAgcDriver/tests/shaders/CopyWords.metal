kernel void main0(SET_PARAMETER(0), uint3 position [[thread_position_in_grid]]) {
    SET_BUFFER(uint, 0, 1)[position.x] = SET_BUFFER(const uint, 0, 0)[position.x];
}
