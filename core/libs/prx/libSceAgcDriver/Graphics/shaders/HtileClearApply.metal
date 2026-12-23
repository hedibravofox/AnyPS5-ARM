struct Cleared {
    float depth [[depth(any)]];
};

fragment Cleared main0(PUSH_PARAMETER) {
    return {PUSH_FLOAT(0)};
}
