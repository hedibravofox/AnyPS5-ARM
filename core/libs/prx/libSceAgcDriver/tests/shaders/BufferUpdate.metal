kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    SET_BUFFER(uint, 0, 0)[position.x] += PUSH_UINT(0);
}
