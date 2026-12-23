kernel void main0(PUSH_PARAMETER, uint3 position [[thread_position_in_grid]], uint3 lane [[thread_position_in_threadgroup]]) {
    threadgroup atomic_uint lineChanged[GROUP_WORDS / LINE_WORDS];
    StagingCopy copy{PUSH_ADDRESS(const uint, 0), PUSH_ADDRESS(const uint, 2), PUSH_ADDRESS(uint, 4), PUSH_ADDRESS(uint, 6), PUSH_UINT(8), PUSH_UINT(9) != 0u, any(PUSH_UINT2(6) != 0u)};
    copy.run(position.x, lane.x, lineChanged);
}
