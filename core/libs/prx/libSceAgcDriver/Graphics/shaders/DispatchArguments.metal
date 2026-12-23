uint groups(uint threads, uint group) {
    return threads / group + (threads % group != 0u ? 1u : 0u);
}

kernel void main0(PUSH_PARAMETER) {
    const device uint* source = PUSH_ADDRESS(const uint, 0);
    device uint* arguments = PUSH_ADDRESS(uint, 2);
    uint x = source[0];
    uint y = source[1];
    uint z = source[2];
    if (PUSH_UINT(7) != 0u) {
        arguments[3] = x;
        arguments[4] = y;
        arguments[5] = z;
        x = groups(x, PUSH_UINT(8));
        y = groups(y, PUSH_UINT(9));
        z = groups(z, PUSH_UINT(10));
    }
    const bool valid = x <= PUSH_UINT(4) && y <= PUSH_UINT(5) && z <= PUSH_UINT(6);
    arguments[0] = valid ? x : 0u;
    arguments[1] = valid ? y : 0u;
    arguments[2] = valid ? z : 0u;
}
