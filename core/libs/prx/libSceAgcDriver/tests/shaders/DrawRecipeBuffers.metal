fragment float4 main0(SET_PARAMETER(0)) {
    device const uint* source = SET_BUFFER(uint, 0, 0);
    return as_type<float4>(uint4(source[0], source[1], source[2], source[3]));
}
