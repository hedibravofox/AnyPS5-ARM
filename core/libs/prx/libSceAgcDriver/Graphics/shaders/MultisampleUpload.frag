#version 450

layout(constant_id = 0) const uint ELEMENT_BYTES = 4u;
layout(set = 0, binding = 0, std430) readonly buffer Input { uint data[]; } sourceBuffer;

layout(location = 0) out uvec4 destinationColor;
layout(push_constant) uniform Push {
    uint width;
    uint fragments;
    uint firstElement;
    uint elements;
} params;

uvec4 readElement(uint index) {
    uint address = index * ELEMENT_BYTES;
    uvec4 value = uvec4(0u);
    if (ELEMENT_BYTES < 4u) {
        value.x = (sourceBuffer.data[address >> 2u] >> ((address & 3u) * 8u)) & (ELEMENT_BYTES == 1u ? 255u : 65535u);
    } else {
        for (uint component = 0u; component < ELEMENT_BYTES / 4u; ++component) value[component] = sourceBuffer.data[(address >> 2u) + component];
    }
    return value;
}

void main() {
    uvec2 pixel = uvec2(gl_FragCoord.xy);
    uint element = (pixel.y * params.width + pixel.x) * params.fragments + uint(gl_SampleID);
    uint index = element - params.firstElement;
    if (element < params.firstElement || index >= params.elements) discard;
    destinationColor = readElement(index);
}
