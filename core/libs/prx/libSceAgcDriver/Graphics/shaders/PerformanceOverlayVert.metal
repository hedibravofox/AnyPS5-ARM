struct Rectangle {
    int4 area [[attribute(0)]];
    uint color [[attribute(1)]];
};

struct Corner {
    VERTEX_POSITION;
    uint paletteIndex [[user(locn0)]] [[flat]];
};

vertex Corner main0(Rectangle rectangle [[stage_in]], uint vertexIndex [[vertex_id]], PUSH_PARAMETER) {
    const float2 corner = float2(float(vertexIndex & 1u), float((vertexIndex >> 1u) & 1u));
    const float2 pixel = float2(rectangle.area.xy) + corner * float2(rectangle.area.zw);
    Corner result;
    result.position = vertexPosition(float4(pixel / PUSH_FLOAT2(28) * 2.0f - 1.0f, 0.0f, 1.0f));
    result.paletteIndex = rectangle.color;
    return result;
}
