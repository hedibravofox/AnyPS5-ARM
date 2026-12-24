struct Corner {
    VERTEX_POSITION;
    float3 color [[user(locn0)]];
};

vertex Corner main0(uint vertexIndex [[vertex_id]]) {
    const float2 positions[3] = {float2(-0.8f, -0.7f), float2(0.8f, -0.7f), float2(0.0f, 0.8f)};
    const float3 colors[3] = {float3(1.0f, 0.15f, 0.1f), float3(0.1f, 1.0f, 0.2f), float3(0.15f, 0.3f, 1.0f)};
    return {vertexPosition(float4(positions[vertexIndex], 0.5f, 1.0f)), colors[vertexIndex]};
}
