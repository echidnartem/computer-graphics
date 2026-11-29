#version 450

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec3 world_normal;
layout(location = 2) in vec3 vertex_color;
layout(location = 0) out vec4 out_color;

layout(set = 0, binding = 0, std140) uniform SceneUniforms {
    mat4 view_projection;
    vec4 camera_position;
    vec4 camera_forward;
    vec4 ambient;
    vec4 directional_direction;
    vec4 directional_color;
} scene;

layout(set = 1, binding = 0, std140) uniform ModelUniforms {
    mat4 model;
    mat4 normal_matrix;
    vec4 albedo;
    vec4 specular;
} object;

struct PointLight {
    vec4 position;
    vec4 color;
};

struct SpotLight {
    vec4 position;
    vec4 color;
    vec4 direction;
    vec4 cone;
};

layout(set = 0, binding = 1, std430) readonly buffer PointLights {
    uvec4 header;
    PointLight lights[];
} point_lights;

layout(set = 0, binding = 2, std430) readonly buffer SpotLights {
    uvec4 header;
    SpotLight lights[];
} spot_lights;

const float min_distance_squared = 1e-4;

vec3 normalizeOrZero(vec3 vector) {
    return vector * inversesqrt(max(dot(vector, vector), 1e-12));
}

vec3 blinnPhong(vec3 normal, vec3 to_view, vec3 to_light, vec3 albedo, vec3 radiance) {
    float diffuse = dot(normal, to_light);
    if (diffuse <= 0.0) {
        return vec3(0.0);
    }

    vec3 halfway = normalizeOrZero(to_light + to_view);
    float highlight = pow(max(dot(normal, halfway), 0.0), max(object.specular.a, 1.0));
    return (albedo * diffuse + object.specular.rgb * highlight) * radiance;
}

float coneFactor(SpotLight light, vec3 to_light) {
    float cosine = dot(normalizeOrZero(light.direction.xyz), -to_light);
    float inner = light.cone.x;
    float outer = light.cone.y;
    return inner > outer ? smoothstep(outer, inner, cosine) : step(outer, cosine);
}

void main() {
    vec3 normal = normalizeOrZero(world_normal);
    vec3 to_view = scene.camera_position.w > 0.5
        ? -normalizeOrZero(scene.camera_forward.xyz)
        : normalizeOrZero(scene.camera_position.xyz - world_position);
    vec3 albedo = object.albedo.rgb * mix(vec3(1.0), vertex_color, object.albedo.a);

    vec3 color = albedo * scene.ambient.rgb * scene.ambient.a;
    vec3 directional_radiance = scene.directional_color.rgb * scene.directional_color.a;
    color += blinnPhong(normal, to_view, -normalizeOrZero(scene.directional_direction.xyz),
                       albedo, directional_radiance);

    uint point_count = min(point_lights.header.x, uint(point_lights.lights.length()));
    for (uint i = 0; i < point_count; ++i) {
        PointLight light = point_lights.lights[i];
        vec3 offset = light.position.xyz - world_position;
        float distance_squared = max(dot(offset, offset), min_distance_squared);
        vec3 radiance = light.color.rgb * (light.color.a / distance_squared);
        color += blinnPhong(normal, to_view, normalizeOrZero(offset), albedo, radiance);
    }

    uint spot_count = min(spot_lights.header.x, uint(spot_lights.lights.length()));
    for (uint i = 0; i < spot_count; ++i) {
        SpotLight light = spot_lights.lights[i];
        vec3 offset = light.position.xyz - world_position;
        vec3 to_light = normalizeOrZero(offset);
        float distance_squared = max(dot(offset, offset), min_distance_squared);
        float attenuation = coneFactor(light, to_light) / distance_squared;
        vec3 radiance = light.color.rgb * (light.color.a * attenuation);
        color += blinnPhong(normal, to_view, to_light, albedo, radiance);
    }

    out_color = vec4(color, 1.0);
}
