kernel void main0(PUSH_PARAMETER) {
    const device uint* record = PUSH_ADDRESS(const uint, 0);
    device uint* arguments = PUSH_ADDRESS(uint, 2);
    const uint indexCount = PUSH_UINT(4);
    const uint inputSize = PUSH_UINT(5);
    const uint inputStep = PUSH_UINT(6);
    const uint primitivesPerGroup = PUSH_UINT(7);
    const uint maxGroups = PUSH_UINT(8);
    const uint maxInstances = PUSH_UINT(9);
    const uint maxTotal = PUSH_UINT(10);
    const uint firstIgnored = PUSH_UINT(11);
    const uint count = record[0];
    const uint instances = record[1];
    const uint first = firstIgnored != 0u ? 0u : record[2];
    const uint effective = first < indexCount ? min(count, indexCount - first) : 0u;
    uint groups = 0u;
    if (effective >= inputSize && instances != 0u) {
        groups = (effective - inputSize) / inputStep / primitivesPerGroup + 1u;
        if (groups > maxGroups || instances > maxInstances || groups > maxTotal / instances) groups = 0u;
    }
    arguments[0] = groups;
    arguments[1] = groups != 0u ? instances : 0u;
    arguments[2] = groups != 0u ? 1u : 0u;
    arguments[3] = effective;
    arguments[4] = first;
}
