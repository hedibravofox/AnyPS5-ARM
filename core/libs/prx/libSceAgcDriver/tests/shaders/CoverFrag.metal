struct Covered {
    float4 color [[color(0)]];
#if APS5_MSL_SAMPLE_MASK != 0xffffffffu
    uint coverage [[sample_mask]];
#endif
};

fragment Covered main0() {
    Covered result;
    result.color = float4(1.0f);
#if APS5_MSL_SAMPLE_MASK != 0xffffffffu
    result.coverage = APS5_MSL_SAMPLE_MASK;
#endif
    return result;
}
