kernel void main0(PUSH_PARAMETER) {
    device uint* counter = PUSH_ADDRESS(uint, 0);
    const device uint* dumps = PUSH_ADDRESS(const uint, 2);
    const uint firstDump = PUSH_UINT(4);
    const uint dumpCount = PUSH_UINT(5);
    const uint lastSegment = PUSH_UINT(7);
    const uint phase = PUSH_UINT(8);
    uint low = counter[0];
    uint high = counter[1];
    uint segment = PUSH_UINT(6);
    for (uint dump = firstDump; dump < firstDump + dumpCount; ++dump) {
        const uint end = dumps[dump * 4u + 2u];
        for (; segment < end; ++segment) {
            uint carry;
            low = addWithCarry(low, counter[4u + 2u * segment], carry);
            high = high + counter[5u + 2u * segment] + carry;
        }
        device uint* target = reinterpret_cast<device uint*>(as_type<ulong>(uint2(dumps[dump * 4u], dumps[dump * 4u + 1u])));
        const uint blocks = dumps[dump * 4u + 3u];
        const uint first = ctz(blocks);
        for (uint db = 0u; db < 16u; ++db) {
            if ((blocks & (1u << db)) == 0u) continue;
            if (phase == 0u) target[db * 4u + 1u] = db == first ? (high & 0x7fffffffu) : 0u;
            else if (phase == 1u) target[db * 4u] = db == first ? low : 0u;
            else target[db * 4u + 1u] = (db == first ? high : 0u) | 0x80000000u;
        }
    }
    if (phase != 2u && dumpCount != 0u) return;
    for (; segment < lastSegment; ++segment) {
        uint carry;
        low = addWithCarry(low, counter[4u + 2u * segment], carry);
        high = high + counter[5u + 2u * segment] + carry;
    }
    counter[0] = low;
    counter[1] = high;
}
