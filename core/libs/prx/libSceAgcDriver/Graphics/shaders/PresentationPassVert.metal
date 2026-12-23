struct Corner {
    VERTEX_POSITION;
};

vertex Corner main0(uint vertexIndex [[vertex_id]]) {
    const float2 corner = float2(float((vertexIndex << 1u) & 2u), float(vertexIndex & 2u));
    Corner result;
    result.position = vertexPosition(float4(corner * 2.0f - 1.0f, 0.0f, 1.0f));
    return result;
}
