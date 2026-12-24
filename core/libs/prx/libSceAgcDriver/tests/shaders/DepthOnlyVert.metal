struct Corner {
    VERTEX_POSITION;
};

vertex Corner main0(uint vertexIndex [[vertex_id]]) {
    return {vertexPosition(float4(vertexIndex == 1u ? 3.0f : -1.0f, vertexIndex == 2u ? 3.0f : -1.0f, 0.0f, 1.0f))};
}
