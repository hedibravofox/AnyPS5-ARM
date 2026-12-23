struct Presentation {
    constant texture2d<uint>& source;
    const device float* pqNits;
    int2 sourceSize;
    uint mode;
    float whiteNits;

    float4 decode(uint word) {
        const bool redLow = (mode & 2u) != 0u;
        if ((mode & 16u) != 0u) return float4(pqTexelToSdr(pqNits, word, redLow, whiteNits), 1.0f);
        uint4 channels;
        float levels = 255.0f;
        if ((mode & 1u) != 0u) {
            channels = uint4(word & 0x3ffu, (word >> 10u) & 0x3ffu, (word >> 20u) & 0x3ffu, 0u);
            if ((mode & 4u) != 0u) levels = 1023.0f;
            else channels >>= 2u;
            channels.w = uint(levels);
        } else {
            channels = uint4(word & 0xffu, (word >> 8u) & 0xffu, (word >> 16u) & 0xffu, word >> 24u);
        }
        const float4 value = float4(channels) / levels;
        return redLow ? value : value.zyxw;
    }

    float4 texel(int2 position) {
        return decode(source.read(uint2(clamp(position, int2(0), sourceSize - 1)), 0).x);
    }
};

fragment float4 main0(float4 position [[position]], SET_PARAMETER(0), PUSH_PARAMETER) {
    const int2 size = PUSH_INT2(2);
    const int2 pixel = int2(position.xy) - PUSH_INT2(0);
    if (any(pixel < 0) || any(pixel >= size)) return float4(0.0f, 0.0f, 0.0f, 1.0f);
    Presentation presentation{SET_TEXTURE(texture2d<uint>, 0, 0), SET_BUFFER(const float, 0, 1), PUSH_INT2(4), PUSH_UINT(7), PUSH_FLOAT(8)};
    if ((presentation.mode & 8u) != 0u) return presentation.texel(pixel * PUSH_INT(6));
    if (all(size == presentation.sourceSize)) return presentation.texel(pixel);
    const float2 at = (float2(pixel) + 0.5f) * float2(presentation.sourceSize) / float2(size) - 0.5f;
    const float2 base = floor(at);
    const float2 weight = at - base;
    const int2 corner = int2(base);
    const float4 top = mix(presentation.texel(corner), presentation.texel(corner + int2(1, 0)), weight.x);
    const float4 bottom = mix(presentation.texel(corner + int2(0, 1)), presentation.texel(corner + int2(1, 1)), weight.x);
    return mix(top, bottom, weight.y);
}
