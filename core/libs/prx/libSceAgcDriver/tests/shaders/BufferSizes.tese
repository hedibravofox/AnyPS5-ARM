#version 460

layout(triangles, equal_spacing, cw) in;
layout(location = 0) in vec4 colors[];
layout(location = 0) out vec4 color;
layout(std430, set = 0, binding = 0) readonly buffer Offsets {
    vec4 values[];
} offsets;

void main() {
    gl_Position = gl_in[0].gl_Position * gl_TessCoord.x + gl_in[1].gl_Position * gl_TessCoord.y + gl_in[2].gl_Position * gl_TessCoord.z;
    color = colors[0] + offsets.values[min(uint(gl_PrimitiveID), uint(offsets.values.length()) - 1u)];
}
