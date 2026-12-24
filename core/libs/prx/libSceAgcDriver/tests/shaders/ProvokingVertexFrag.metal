struct Corner {
    float4 color [[user(locn0)]] [[flat]];
};

fragment float4 main0(Corner corner [[stage_in]]) {
    return corner.color;
}
