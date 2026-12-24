struct Result {
    float depth [[depth(any)]];
#if APS5_MSL_SAMPLE_MASK != 0xffffffffu
    uint coverage [[sample_mask]];
#endif
};

static Result written(float depth) {
    Result result;
    result.depth = depth;
#if APS5_MSL_SAMPLE_MASK != 0xffffffffu
    result.coverage = APS5_MSL_SAMPLE_MASK;
#endif
    return result;
}

#if DEPTH_FROM_PUSH
fragment Result main0(PUSH_PARAMETER) {
    return written(PUSH_FLOAT(0));
}
#elif DEPTH_FROM_IMAGE
#define DEPTH_IMAGE(binding) SET_TEXTURE(texture2d_ms<float>, 0, binding)

fragment Result main0(SET_PARAMETER(0)) {
    return written(DEPTH_IMAGE(DEPTH_BINDING).read(uint2(0u), 0u).x);
}
#else
fragment Result main0() {
    return written(as_type<float>(DEPTH_BITS));
}
#endif
