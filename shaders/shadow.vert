#version 450

layout(location = 0) in vec3 in_position;

layout(push_constant) uniform ShadowTransform {
    mat4 mvp;
} shadow;

void main() {
    gl_Position = shadow.mvp * vec4(in_position, 1.0);
}
