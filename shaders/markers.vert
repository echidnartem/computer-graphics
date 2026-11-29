#version 450

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_color;

layout(set = 0, binding = 0, std140) uniform Scene {
    mat4 view_projection;
} scene;

layout(location = 0) out vec3 marker_color;

void main() {
    gl_Position = scene.view_projection * vec4(in_position, 1.0);
    marker_color = in_color;
}
