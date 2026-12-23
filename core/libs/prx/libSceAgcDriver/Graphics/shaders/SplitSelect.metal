#define STALL_WORD 0u
#define ROUND_WORD 1u
#define ROUND_STATE_WORD 7u
#define TARGET_WORDS 4u
#define MAX_TARGETS 64u
#define COUNT_WORDS (TARGET_WORDS + 2u * MAX_TARGETS)
#define ARGUMENT_WORDS (COUNT_WORDS + MAX_TARGETS + 4u)

struct Selection {
    device uint* state;
    device uint* words;
    uint lanesPerGroup;
    uint targetAt;
    uint capacity;
    uint targets;
    uint listBase;
    uint groups;
    uint groupBase;

    uint find(uint low, uint high) {
        for (uint target = 0u; target < targets; ++target) {
            if (words[TARGET_WORDS + 2u * target] == low && words[TARGET_WORDS + 2u * target + 1u] == high) return target;
        }
        return targets;
    }

    void append(uint target, uint group) {
        const uint slot = atomicAdd(words + COUNT_WORDS + target, 1u);
        state[listBase + target * groups + slot] = group;
    }

    void selectGroups(uint group) {
        if (group >= groups) return;
        if (groupBase + group >= state[2] * state[3] * state[4]) return;
        uint2 called = uint2(0u);
        bool calling = false;
        uint last = targets;
        uint lastLow = 0u;
        uint lastHigh = 0u;
        for (uint index = 0u; index < lanesPerGroup; ++index) {
            const uint lane = group * lanesPerGroup + index;
            if (lane >= capacity) break;
            const uint low = state[targetAt + lane];
            const uint high = state[targetAt + capacity + lane];
            if ((low | high) == 0u) continue;
            calling = true;
            if (last == targets || low != lastLow || high != lastHigh) {
                last = find(low, high);
                lastLow = low;
                lastHigh = high;
            }
            if (last == targets) {
                atomicOr(words + STALL_WORD, 1u);
                continue;
            }
            if (last < 32u) called.x |= 1u << last;
            else called.y |= 1u << (last - 32u);
        }
        for (uint target = 0u; target < targets; ++target) {
            const bool marked = target < 32u ? (called.x & (1u << target)) != 0u : (called.y & (1u << (target - 32u))) != 0u;
            if (marked) append(target, group);
        }
        if (calling) append(targets, group);
    }

    void finishArguments(uint target) {
        if (target > targets) return;
        const bool stalled = words[STALL_WORD] != 0u;
        const uint count = words[COUNT_WORDS + target];
        device uint* arguments = words + ARGUMENT_WORDS + 4u * target;
        arguments[0] = stalled ? 0u : count;
        arguments[1] = 1u;
        arguments[2] = 1u;
        words[COUNT_WORDS + target] = 0u;
        if (target != 0u) return;
        const uint ran = words[ROUND_WORD] + (stalled ? 0u : 1u);
        words[ROUND_WORD] = ran;
        state[ROUND_STATE_WORD] = ran;
    }
};

kernel void main0(SET_PARAMETER(0), SET_PARAMETER(1), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    Selection selection{SET_BUFFER(uint, 0, 0), SET_BUFFER(uint, 1, 0), PUSH_UINT(0), PUSH_UINT(1), PUSH_UINT(2), PUSH_UINT(3), PUSH_UINT(4), PUSH_UINT(5), PUSH_UINT(6)};
    if (PUSH_UINT(7) == 0u) selection.selectGroups(position.x);
    else selection.finishArguments(position.x);
}
