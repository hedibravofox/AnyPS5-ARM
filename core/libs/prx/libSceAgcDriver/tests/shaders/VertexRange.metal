struct Input {
    float4 offset [[attribute(0)]];
};

struct Corner {
    VERTEX_POSITION;
};

vertex Corner main0(Input input [[stage_in]], uint vertexIndex [[vertex_id]]) {
    const float2 positions[3] = {float2(-1.0f, -1.0f), float2(3.0f, -1.0f), float2(-1.0f, 3.0f)};
    return {vertexPosition(float4(positions[vertexIndex % 3u] + float2(input.offset.x, 0.0f), 0.5f, 1.0f))};
}
