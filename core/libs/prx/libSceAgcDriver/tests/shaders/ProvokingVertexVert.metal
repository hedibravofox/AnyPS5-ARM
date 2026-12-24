struct Corner {
    VERTEX_POSITION;
    float4 color [[user(locn0)]] [[flat]];
};

vertex Corner main0(uint vertexIndex [[vertex_id]]) {
    const float2 positions[6] = {
        float2(-0.75f, 0.75f), float2(-0.75f, -0.75f), float2(0.75f, 0.75f),
        float2(0.75f, -0.75f), float2(0.75f, 0.75f), float2(-0.75f, -0.75f)};
    const float4 colors[6] = {
        float4(1.0f, 0.0f, 0.0f, 1.0f), float4(0.0f, 1.0f, 0.0f, 1.0f), float4(0.0f, 0.0f, 1.0f, 1.0f),
        float4(1.0f, 1.0f, 0.0f, 1.0f), float4(0.0f, 1.0f, 1.0f, 1.0f), float4(1.0f, 0.0f, 1.0f, 1.0f)};
    return {vertexPosition(float4(positions[vertexIndex], 0.5f, 1.0f)), colors[vertexIndex]};
}
