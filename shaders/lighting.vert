#version 450

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 2) in vec3 in_normal;

layout(set = 0, binding = 0, std140) uniform SceneUniforms {
    mat4 view_projection;
    vec4 camera_position;
    vec4 camera_forward;
    vec4 ambient;
    vec4 directional_direction;
    vec4 directional_color;
    mat4 sun_view_projection;
    mat4 spot_view_projection;
    ivec4 shadow_options;
} scene;

layout(set = 1, binding = 0, std140) uniform ModelUniforms {
    mat4 model;
    mat4 normal_matrix;
    vec4 specular;
} object;

layout(location = 0) out vec3 world_position;
layout(location = 1) out vec3 world_normal;
layout(location = 2) out vec2 texture_uv;

void main() {
    vec4 position = object.model * vec4(in_position, 1.0);
    world_position = position.xyz;
    world_normal = mat3(object.normal_matrix) * in_normal;
    texture_uv = in_uv;
    gl_Position = scene.view_projection * position;
}
