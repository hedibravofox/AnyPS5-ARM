struct Corner {
    uint paletteIndex [[user(locn0)]] [[flat]];
};

fragment float4 main0(Corner corner [[stage_in]], PUSH_PARAMETER) {
    const uint entry = corner.paletteIndex < 7u ? corner.paletteIndex : 0u;
    return PUSH_FLOAT4(entry * 4u);
}
