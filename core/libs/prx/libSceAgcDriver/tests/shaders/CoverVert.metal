struct Corner {
    VERTEX_POSITION;
};

vertex Corner main0(uint vertexIndex [[vertex_id]]) {
    const float2 corner = float2(float((vertexIndex << 1u) & 2u), float(vertexIndex & 2u));
    return {vertexPosition(float4(corner * 2.0f - 1.0f, 0.5f, 1.0f))};
}
