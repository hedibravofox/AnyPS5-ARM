inline uint d24ToD16(uint value) {
    value &= 0xffffffu;
    const uint quotient = value / 65793u;
    const uint remainder = value - quotient * 65793u;
    return quotient * 257u + (remainder * 257u + 32896u) / 65793u;
}

inline uint roundedShift(uint value, uint scale, uint shift) {
    if (shift >= 41u) return 0u;
    const uint high = mulhi(value, scale);
    const uint low = value * scale;
    uint quotient;
    bool tie;
    bool sticky;
    if (shift == 0u) {
        quotient = low;
        tie = false;
        sticky = high != 0u;
    } else if (shift < 32u) {
        quotient = (low >> shift) | (high << (32u - shift));
        tie = ((low >> (shift - 1u)) & 1u) != 0u;
        sticky = (low & ((1u << (shift - 1u)) - 1u)) != 0u;
    } else if (shift == 32u) {
        quotient = high;
        tie = (low & 0x80000000u) != 0u;
        sticky = (low & 0x7fffffffu) != 0u;
    } else {
        quotient = high >> (shift - 32u);
        tie = ((high >> (shift - 33u)) & 1u) != 0u;
        sticky = (high & ((1u << (shift - 33u)) - 1u)) != 0u || low != 0u;
    }
    if (tie && (sticky || (quotient & 1u) != 0u)) ++quotient;
    return quotient;
}

inline uint d16ToD32(uint value) {
    return as_type<uint>(float(value) * as_type<float>(0x37800080u));
}

inline uint d16ToD24(uint value) {
    const uint bits = d16ToD32(value);
    if (bits == 0u) return 0u;
    return roundedShift(0x800000u | (bits & 0x7fffffu), 0xffffffu, 150u - (bits >> 23u));
}

inline uint d32ToD16(uint bits, device uint* fault) {
    const bool negative = (bits >> 31u) != 0u;
    const uint exponent = (bits >> 23u) & 0xffu;
    const uint mantissa = bits & 0x7fffffu;
    if (exponent == 0xffu) {
        atomicOr(fault, 1u);
        return !negative && mantissa == 0u ? 0xffffu : 0u;
    }
    if (negative) return 0u;
    if (exponent == 0u) return mantissa == 0u ? 0u : roundedShift(mantissa, 65535u, 149u);
    if (exponent >= 127u) return 0xffffu;
    return roundedShift(0x800000u | mantissa, 65535u, 150u - exponent);
}

kernel void main0(SET_PARAMETER(0), PUSH_PARAMETER, uint3 position [[thread_position_in_grid]]) {
    device uint* fault = SET_BUFFER(uint, 0, 2);
    const uint pair = position.x;
    const uint row = position.y;
    if (pair >= PUSH_UINT(2) || row >= PUSH_UINT(3)) return;
    device const uint* source = SET_BUFFER(uint, 0, 0) + PUSH_UINT(0) + row * PUSH_UINT(4);
    device uint* destination = SET_BUFFER(uint, 0, 1) + PUSH_UINT(1) + row * PUSH_UINT(5);
    const bool second = pair * 2u + 1u < PUSH_UINT(6);
    const uint mode = PUSH_UINT(7);
    if (mode < 2u) {
        const uint2 codes = uint2(source[pair] & 0xffffu, source[pair] >> 16u);
        destination[pair * 2u] = mode == 0u ? d16ToD24(codes.x) : d16ToD32(codes.x);
        if (second) destination[pair * 2u + 1u] = mode == 0u ? d16ToD24(codes.y) : d16ToD32(codes.y);
        return;
    }
    const uint low = mode == 2u ? d24ToD16(source[pair * 2u]) : d32ToD16(source[pair * 2u], fault);
    uint high = 0u;
    if (second) high = mode == 2u ? d24ToD16(source[pair * 2u + 1u]) : d32ToD16(source[pair * 2u + 1u], fault);
    destination[pair] = low | (high << 16u);
}
