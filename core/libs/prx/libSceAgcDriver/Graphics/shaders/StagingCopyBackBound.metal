kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]], uint3 lane [[thread_position_in_threadgroup]]) {
    threadgroup atomic_uint lineChanged[GROUP_WORDS / LINE_WORDS];
    StagingCopy copy{SET_BUFFER(const uint, 0, 0) + PUSH_UINT(0), SET_BUFFER(const uint, 0, 1) + PUSH_UINT(1), SET_BUFFER(uint, 0, 2) + PUSH_UINT(2), SET_BUFFER(uint, 0, 3), PUSH_UINT(3), PUSH_UINT(4) != 0u, PUSH_UINT(5) != 0u};
    copy.run(position.x, lane.x, lineChanged);
}
