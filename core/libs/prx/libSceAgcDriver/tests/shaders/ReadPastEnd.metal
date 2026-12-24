kernel void main0(SET_PARAMETER(0)) {
    const device uint* bytes = reinterpret_cast<const device uint*>(aps5_set0[APS5_SIZE_SLOT_0]);
    SET_BUFFER(uint, 0, 1)[0] = bytes[APS5_SLOT_0_0] / 4u > PAST_END ? SET_BUFFER(uint, 0, 0)[PAST_END] : 0u;
}
