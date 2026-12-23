#if SINT_SAMPLES
using Element = int;
#elif UINT_SAMPLES || PACKED_SAMPLES
using Element = uint;
#else
using Element = float;
#endif
using Samples = texture2d_ms<Element>;

#if PACKED_SAMPLES
inline uint averageField(constant Samples& source, uint2 texel, uint samples, uint offset, uint mantissaBits) {
    const uint mask = (1u << mantissaBits) - 1u;
    uint2 sum = uint2(0u);
    bool nan = false;
    bool infinity = false;
    for (uint sample = 0u; sample < samples; ++sample) {
        const uint raw = extract_bits(source.read(texel, sample).x, offset, mantissaBits + 5u);
        const uint exponent = raw >> mantissaBits;
        const uint mantissa = raw & mask;
        if (exponent == 31u) {
            nan = nan || mantissa != 0u;
            infinity = infinity || mantissa == 0u;
            continue;
        }
        const uint significand = exponent == 0u ? mantissa : mantissa | (1u << mantissaBits);
        const uint shift = exponent == 0u ? 0u : exponent - 1u;
        uint carry;
        sum.x = addWithCarry(sum.x, significand << shift, carry);
        sum.y += carry + (shift == 0u ? 0u : significand >> (32u - shift));
    }
    if (nan) return (31u << mantissaBits) | (1u << (mantissaBits - 1u));
    if (infinity) return 31u << mantissaBits;
    const uint divide = ctz(samples);
    const uint2 units = divide == 0u ? sum : uint2((sum.x >> divide) | (sum.y << (32u - divide)), sum.y >> divide);
    if (units.y == 0u && units.x <= mask) return units.x;
    const uint top = units.y != 0u ? 63u - clz(units.y) : 31u - clz(units.x);
    const uint drop = top - mantissaBits;
    const uint kept = drop == 0u ? units.x : (units.x >> drop) | (units.y << (32u - drop));
    return ((drop + 1u) << mantissaBits) | (kept & mask);
}
#endif

fragment vec<Element, 4> main0(SET_PARAMETER(0), float4 position [[position]]) {
    constant Samples& source = SET_TEXTURE(Samples, 0, 0);
    const uint2 texel = uint2(position.xy);
#if PACKED_SAMPLES
    const uint samples = source.get_num_samples();
    return uint4(averageField(source, texel, samples, 0u, 5u) | (averageField(source, texel, samples, 10u, 6u) << 10u) | (averageField(source, texel, samples, 21u, 6u) << 21u), 0u, 0u, 0u);
#else
    return source.read(texel, 0u);
#endif
}
