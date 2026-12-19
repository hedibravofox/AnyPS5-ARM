#version 460

layout(vertices = 3) out;
layout(location = 0) out vec4 colors[];
layout(std430, set = 0, binding = 0) readonly buffer Levels {
    float values[];
} levels;

void main() {
    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    colors[gl_InvocationID] = vec4(float(levels.values.length()));
    if (gl_InvocationID == 0) {
        gl_TessLevelOuter[0] = levels.values[0];
        gl_TessLevelOuter[1] = levels.values[0];
        gl_TessLevelOuter[2] = levels.values[0];
        gl_TessLevelInner[0] = levels.values[0];
    }
}
