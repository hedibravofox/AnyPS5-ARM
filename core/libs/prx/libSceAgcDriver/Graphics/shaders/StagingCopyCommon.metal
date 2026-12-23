#define LINE_WORDS 8u
#define GROUP_WORDS 64u

inline uint differingBytes(uint difference) {
    uint folded = difference | (difference >> 1u);
    folded |= folded >> 2u;
    folded |= folded >> 4u;
    return (folded & 0x01010101u) * 0xffu;
}

struct StagingCopy {
    const device uint* result;
    const device uint* snapshot;
    device uint* target;
    device uint* counter;
    uint count;
    bool always;
    bool counting;

    void run(uint index, uint lane, threadgroup atomic_uint* lineChanged) {
        if (lane < GROUP_WORDS / LINE_WORDS) atomic_store_explicit(&lineChanged[lane], 0u, memory_order_relaxed);
        threadgroup_barrier(mem_flags::mem_threadgroup);
        const bool inside = index < count;
        uint value = 0u;
        uint before = 0u;
        uint changed = 0u;
        if (inside) {
            value = result[index];
            before = snapshot[index];
            changed = differingBytes(value ^ before);
            if (changed != 0u || always) atomic_fetch_or_explicit(&lineChanged[lane / LINE_WORDS], 1u, memory_order_relaxed);
        }
        threadgroup_barrier(mem_flags::mem_threadgroup);
        if (!inside || atomic_load_explicit(&lineChanged[lane / LINE_WORDS], memory_order_relaxed) == 0u) return;
        const uint held = target[index];
        const uint kept = differingBytes(held ^ before);
        const uint stored = always ? 0xffffffffu : changed & ~kept;
        target[index] = (held & ~stored) | (value & stored);
        if (counting && (changed & kept) != 0u) atomicAdd(counter, 1u);
    }
};
