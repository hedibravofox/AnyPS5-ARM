#define DEPTH_ASPECT 2u
#define STENCIL_ASPECT 4u

inline uint clearedAspects(uint word, bool stencil) {
    uint cleared = (word & 0xfu) == 0u ? DEPTH_ASPECT : 0u;
    if (stencil && ((word >> 8u) & 0x3u) == 0u) cleared |= STENCIL_ASPECT;
    return cleared;
}

inline uint expandedWord(uint word, uint cleared, bool stencil) {
    if (!stencil) return (cleared & DEPTH_ASPECT) != 0u ? 0xfffc000fu : word;
    if ((cleared & DEPTH_ASPECT) != 0u) word = (word & 0x3f0u) | 0xfffff00fu;
    if ((cleared & STENCIL_ASPECT) != 0u) word |= 0x3f0u;
    return word;
}

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    device uint* htile = SET_BUFFER(uint, 0, 0) + PUSH_UINT(0);
    device uint* aspects = SET_BUFFER(uint, 0, 1);
    device uint* draws = aspects + 1;
    const uint index = position.x;
    const uint count = PUSH_UINT(1);
    const bool stencil = PUSH_UINT(2) != 0u;
    if (PUSH_UINT(3) == 0u) {
        if (index < count) atomicAnd(aspects, clearedAspects(htile[index], stencil));
        return;
    }
    const uint cleared = *aspects;
    if (index < count && cleared != 0u) htile[index] = expandedWord(htile[index], cleared, stencil);
    if (index != 0u) return;
    draws[0] = 3u;
    draws[1] = uint((cleared & DEPTH_ASPECT) != 0u);
    draws[2] = 0u;
    draws[3] = 0u;
    draws[4] = 3u;
    draws[5] = uint((cleared & STENCIL_ASPECT) != 0u);
    draws[6] = 0u;
    draws[7] = 0u;
}
