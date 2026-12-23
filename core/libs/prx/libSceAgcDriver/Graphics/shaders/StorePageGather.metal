#define PAGE_SHIFT 12u
#define PAGE_WORDS 1024u
#define MASK_WORDS 128u
#define PROBES 16u
#define CHUNK_SHIFT 17u
#define CHUNK_PAGES 32u
#define SLOT_LIMIT 2048u
#define NONE 0xffffffffu

struct Gather {
    device uint* fault;
    device uint* pages;
    ulong base;
    uint slots;
    uint overflowWord;

    uint claimPage(ulong address) {
        const uint key = uint((address - base) >> PAGE_SHIFT) + 1u;
        const uint hash = (key * 0x9e3779b1u) >> (32u - ctz(slots));
        for (uint probe = 0u; probe < PROBES; ++probe) {
            const uint slot = (hash + probe) & (slots - 1u);
            const uint previous = atomicCompareExchange(pages + slot, 0u, key);
            if (previous == 0u) return slot;
            if (previous == key) return NONE;
        }
        atomicOr(fault + overflowWord, 1u);
        return NONE;
    }
};

kernel void main0(PUSH_PARAMETER, uint3 group [[threadgroup_position_in_grid]], uint3 groups [[threadgroups_per_grid]], uint lane [[thread_index_in_threadgroup]], uint3 groupSize [[threads_per_threadgroup]]) {
    threadgroup uint claimed;
    Gather gather{PUSH_ADDRESS(uint, 0), PUSH_ADDRESS(uint, 2), as_type<ulong>(PUSH_UINT2(6)), PUSH_UINT(9), PUSH_UINT(13)};
    const device ulong* targets = PUSH_ADDRESS(const ulong, 4);
    const uint count = PUSH_UINT(8);
    const uint claims = min(gather.fault[PUSH_UINT(10)], SLOT_LIMIT);
    for (uint claim = group.x; claim < claims; claim += groups.x) {
        const uint record = gather.fault[PUSH_UINT(12) + claim];
        const uint key = gather.fault[PUSH_UINT(11) + 2u * record];
        const uint mask = gather.fault[PUSH_UINT(11) + 2u * record + 1u];
        const ulong chunk = ulong(key - 1u) << CHUNK_SHIFT;
        for (uint page = 0u; page < CHUNK_PAGES; ++page) {
            if ((mask & (1u << page)) == 0u) continue;
            const ulong address = chunk + (ulong(page) << PAGE_SHIFT);
            uint first = count;
            uint last = 0u;
            for (uint index = 0u; index < count; ++index) {
                if (address + (1u << PAGE_SHIFT) <= targets[4u * index] || address >= targets[4u * index + 1u]) continue;
                first = min(first, index);
                last = index;
            }
            if (first == count) continue;
            threadgroup_barrier(mem_flags::mem_threadgroup);
            if (lane == 0u) claimed = gather.claimPage(address);
            threadgroup_barrier(mem_flags::mem_threadgroup);
            const uint slot = claimed;
            if (slot == NONE) continue;
            const uint data = gather.slots * (1u + MASK_WORDS) + slot * PAGE_WORDS;
            for (uint word = lane; word < PAGE_WORDS; word += groupSize.x) {
                const ulong at = address + ulong(word) * 4u;
                for (uint index = first; index <= last; ++index) {
                    const device ulong* span = targets + 4u * index;
                    if (at < span[0] || at + 4u > span[1]) continue;
                    gather.pages[data + word] = *reinterpret_cast<const device uint*>(span[2] + (at - span[0]));
                    break;
                }
            }
        }
    }
}
