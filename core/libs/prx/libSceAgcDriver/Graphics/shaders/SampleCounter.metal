kernel void main0(PUSH_PARAMETER) {
    device uint* counter = PUSH_ADDRESS(uint, 0);
    device uint* target = PUSH_ADDRESS(uint, 2);
    const uint count = PUSH_UINT(4);
    const uint store = PUSH_UINT(5);
    const uint blocks = PUSH_UINT(6);
    const uint first = ctz(blocks);
    if (store == 2u) {
        for (uint db = 0u; db < 16u; ++db) {
            if ((blocks & (1u << db)) != 0u) target[db * 4u + 1u] |= 0x80000000u;
        }
        return;
    }
    uint low = counter[0];
    uint high = counter[1];
    for (uint i = 0u; i < count; ++i) {
        uint carry;
        low = addWithCarry(low, counter[4u + 2u * i], carry);
        high = high + counter[5u + 2u * i] + carry;
    }
    if (store == 1u) {
        for (uint db = 0u; db < 16u; ++db) {
            if ((blocks & (1u << db)) != 0u) target[db * 4u + 1u] = db == first ? (high & 0x7fffffffu) : 0u;
        }
        return;
    }
    if (store == 3u) {
        for (uint db = 0u; db < 16u; ++db) {
            if ((blocks & (1u << db)) != 0u) target[db * 4u] = db == first ? low : 0u;
        }
    }
    counter[0] = low;
    counter[1] = high;
}
