struct Corner {
    VERTEX_POSITION;
    float3 color [[user(locn0)]] [[flat]];
};

vertex Corner main0(uint vertexIndex [[vertex_id]]) {
    const float2 positions[6] = {float2(0.0f, 0.0f), float2(0.8f, 0.0f), float2(0.4f, 0.7f), float2(-0.4f, 0.7f), float2(-0.8f, 0.0f), float2(-0.4f, -0.7f)};
    const float3 colors[6] = {float3(1.0f, 1.0f, 1.0f), float3(1.0f, 0.0f, 0.0f), float3(0.0f, 1.0f, 0.0f), float3(0.0f, 0.0f, 1.0f), float3(1.0f, 1.0f, 0.0f), float3(0.0f, 1.0f, 1.0f)};
    return {vertexPosition(float4(positions[vertexIndex % 6u], 0.5f, 1.0f)), colors[vertexIndex % 6u]};
}
