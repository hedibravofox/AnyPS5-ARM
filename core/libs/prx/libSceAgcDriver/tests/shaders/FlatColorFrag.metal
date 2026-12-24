struct Corner {
    float3 color [[user(locn0)]] [[flat]];
};

fragment float4 main0(Corner corner [[stage_in]]) {
    return float4(corner.color, 1.0f);
}
