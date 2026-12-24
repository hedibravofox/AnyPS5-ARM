fragment float4 main0(float4 position [[position]]) {
    const uint index = uint(position.x) + uint(position.y) * 64u;
    const uint word = (index & 1023u) | (((index * 17u + 511u) & 1023u) << 10u)
                    | (((index * 73u + 512u) & 1023u) << 20u) | ((index >> 10u) << 30u);
    return unpack_unorm4x8_to_float(word);
}
