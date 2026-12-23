inline float pqToneMap(float luminance, float relativeWhite) {
    const float knee = 0.75f;
    if (luminance <= knee) return luminance;
    const float t = (luminance - knee) / (1.0f - knee);
    const float w = (relativeWhite - knee) / (1.0f - knee);
    return knee + (1.0f - knee) * t * (1.0f + t / (w * w)) / (1.0f + t);
}

inline float3 pqToSdrLinear(float3 nits, float whiteNits) {
    const float referenceWhite = min(203.0f, whiteNits);
    const float3 bt2020 = nits / referenceWhite;
    float3 rgb = max(float3(
        1.6604910f * bt2020.r - 0.5876411f * bt2020.g - 0.0728499f * bt2020.b,
        -0.1245505f * bt2020.r + 1.1328999f * bt2020.g - 0.0083494f * bt2020.b,
        -0.0181508f * bt2020.r - 0.1005789f * bt2020.g + 1.1187297f * bt2020.b), float3(0.0f));
    const float luminance = 0.2126f * rgb.r + 0.7152f * rgb.g + 0.0722f * rgb.b;
    if (luminance > 0.0f) rgb = min(rgb * (pqToneMap(luminance, whiteNits / referenceWhite) / luminance), float3(1.0f));
    return rgb;
}

inline float srgbEncode(float linear) {
    const float value = clamp(linear, 0.0f, 1.0f);
    return value <= 0.0031308f ? 12.92f * value : 1.055f * pow(value, 1.0f / 2.4f) - 0.055f;
}

inline float3 srgbEncode(float3 linear) {
    return float3(srgbEncode(linear.r), srgbEncode(linear.g), srgbEncode(linear.b));
}

inline float3 pqTexelToSdr(const device float* pqNits, uint texel, bool redLow, float whiteNits) {
    const float3 nits = float3(pqNits[texel & 0x3ffu], pqNits[(texel >> 10u) & 0x3ffu], pqNits[(texel >> 20u) & 0x3ffu]);
    return srgbEncode(pqToSdrLinear(redLow ? nits : nits.zyx, whiteNits));
}
