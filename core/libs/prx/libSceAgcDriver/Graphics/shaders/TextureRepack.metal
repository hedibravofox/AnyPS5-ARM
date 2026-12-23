kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    const uint words = PUSH_UINT(2);
    const uint rowWords = PUSH_UINT(3);
    const uint mode = PUSH_UINT(4);
    const uint index = position.y * rowWords + position.x;
    if (position.x >= rowWords || index >= words) return;
    const uint word = SET_BUFFER(const uint, 0, 0)[PUSH_UINT(0) / 4u + index];
    device uint& destination = SET_BUFFER(uint, 0, 1)[PUSH_UINT(1) / 4u + index];
    if (mode == 0u) {
        destination = ((word >> 21u) & 0x7ffu) | (((word >> 10u) & 0x7ffu) << 11u) | ((word & 0x3ffu) << 22u);
    } else if (mode == 2u) {
        const uint rotated = ((word >> 1u) & 0x7fff7fffu) | ((word & 0x00010001u) << 15u);
        const uint kept = (index == 0u && PUSH_UINT(5) != 0u ? 0x0000ffffu : 0u) | (index + 1u == words && PUSH_UINT(6) != 0u ? 0xffff0000u : 0u);
        destination = kept == 0u ? rotated : (destination & kept) | (rotated & ~kept);
    } else {
        const uint depth = word & 0xffffffu;
        const float scaled = float(depth) * 5.9604644775390625e-8f;
        destination = as_type<uint>(scaled) + uint(depth != 0u);
    }
}
