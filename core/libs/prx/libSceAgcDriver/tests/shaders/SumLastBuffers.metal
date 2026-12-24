kernel void main0(SET_PARAMETER(0)) {
    constant ulong* buffers = &aps5_set0[APS5_SLOT_0_0];
    *reinterpret_cast<device uint*>(buffers[0]) = *reinterpret_cast<device const uint*>(buffers[BUFFERS - 1u]) + *reinterpret_cast<device const uint*>(buffers[BUFFERS - 2u]);
}
