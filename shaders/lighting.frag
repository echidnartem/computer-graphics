#version 450

layout(location = 0) in vec3 world_position;
layout(location = 1) in vec3 world_normal;
layout(location = 2) in vec2 texture_uv;
layout(location = 0) out vec4 out_color;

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

layout(set = 0, binding = 3) uniform sampler2DShadow sun_shadow_map;
layout(set = 0, binding = 4) uniform sampler2DShadow spot_shadow_map;

layout(set = 1, binding = 0, std140) uniform ModelUniforms {
    mat4 model;
    mat4 normal_matrix;
    vec4 specular;
} object;

layout(set = 1, binding = 1) uniform sampler2D albedo_texture;
layout(set = 1, binding = 2) uniform sampler2D specular_texture;
layout(set = 1, binding = 3) uniform sampler2D emissive_texture;

layout(push_constant) uniform SamplingControls {
    float time;
    uint flags;
} sampling;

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
const uint animated_sampling = 1u;

vec2 albedoWarp(vec2 uv, float time) {
    const float tau = 6.2831853;
    return 0.045 * vec2(sin(tau * uv.y + time * 1.35),
                        cos(tau * uv.x - time * 0.95));
}

vec3 animatedAlbedo(vec2 base_uv, vec3 base_color, float time) {
    const float tau = 6.2831853;
    vec2 offset = vec2(cos(time * 0.8), sin(time * 0.8)) * 0.19;
    vec2 second_uv = base_uv + offset + 0.08 * sin(tau * base_uv.yx - time);
    vec3 second_color = texture(albedo_texture, second_uv).rgb;
    float blend = 0.34 + 0.16 * sin(tau * (base_uv.x + base_uv.y) - time * 1.6);
    vec3 tint = 0.87 + 0.13 * cos(time * 1.2 + vec3(0.0, 2.094, 4.189));
    return mix(base_color, second_color, blend) * tint;
}

vec3 normalizeOrZero(vec3 vector) {
    return vector * inversesqrt(max(dot(vector, vector), 1e-12));
}

vec3 blinnPhong(vec3 normal, vec3 to_view, vec3 to_light, vec3 albedo,
              vec3 specular_color, vec3 radiance) {
    float diffuse = dot(normal, to_light);
    if (diffuse <= 0.0) {
        return vec3(0.0);
    }

    vec3 halfway = normalizeOrZero(to_light + to_view);
    float highlight = pow(max(dot(normal, halfway), 0.0), max(object.specular.a, 1.0));
    return (albedo * diffuse + specular_color * highlight) * radiance;
}

float coneFactor(SpotLight light, vec3 to_light) {
    float cosine = dot(normalizeOrZero(light.direction.xyz), -to_light);
    float inner = light.cone.x;
    float outer = light.cone.y;
    return inner > outer ? smoothstep(outer, inner, cosine) : step(outer, cosine);
}

float shadowVisibility(sampler2DShadow shadow_map, mat4 light_view_projection) {
    vec4 clip = light_view_projection * vec4(world_position, 1.0);
    if (clip.w <= 0.0) {
        return 1.0;
    }

    vec3 ndc = clip.xyz / clip.w;
    if (any(greaterThan(abs(ndc.xy), vec2(1.0))) || ndc.z < 0.0 || ndc.z >= 1.0) {
        return 1.0;
    }

    vec2 uv = ndc.xy * 0.5 + 0.5;
    vec2 texel = 1.0 / vec2(textureSize(shadow_map, 0));
    vec2 half_texel = texel * 0.5;
    int radius = clamp(scene.shadow_options.z, 0, 2);
    float visibility = 0.0;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            vec2 tap = clamp(uv + vec2(x, y) * texel, half_texel, 1.0 - half_texel);
            visibility += textureLod(shadow_map, vec3(tap, ndc.z), 0.0);
        }
    }
    int width = 2 * radius + 1;
    return visibility / float(width * width);
}

void main() {
    vec3 normal = normalizeOrZero(world_normal);
    vec3 to_view = scene.camera_position.w > 0.5
        ? -normalizeOrZero(scene.camera_forward.xyz)
        : normalizeOrZero(scene.camera_position.xyz - world_position);
    bool animated = (sampling.flags & animated_sampling) != 0u;
    vec2 base_uv = texture_uv;
    if (animated) {
        base_uv += albedoWarp(texture_uv, sampling.time);
    }
    vec3 albedo = texture(albedo_texture, base_uv).rgb;
    if (animated) {
        albedo = animatedAlbedo(base_uv, albedo, sampling.time);
    }
    vec3 specular_color = texture(specular_texture, base_uv).rgb * object.specular.rgb;
    vec3 emissive = texture(emissive_texture, base_uv).rgb;

    vec3 color = albedo * scene.ambient.rgb * scene.ambient.a;
    vec3 directional_radiance = scene.directional_color.rgb * scene.directional_color.a;
    if (scene.shadow_options.x != 0) {
        directional_radiance *= shadowVisibility(sun_shadow_map, scene.sun_view_projection);
    }
    color += blinnPhong(normal, to_view, -normalizeOrZero(scene.directional_direction.xyz),
                       albedo, specular_color, directional_radiance);

    uint point_count = min(point_lights.header.x, uint(point_lights.lights.length()));
    for (uint i = 0; i < point_count; ++i) {
        PointLight light = point_lights.lights[i];
        vec3 offset = light.position.xyz - world_position;
        float distance_squared = max(dot(offset, offset), min_distance_squared);
        vec3 radiance = light.color.rgb * (light.color.a / distance_squared);
        color += blinnPhong(normal, to_view, normalizeOrZero(offset), albedo, specular_color, radiance);
    }

    uint spot_count = min(spot_lights.header.x, uint(spot_lights.lights.length()));
    for (uint i = 0; i < spot_count; ++i) {
        SpotLight light = spot_lights.lights[i];
        vec3 offset = light.position.xyz - world_position;
        vec3 to_light = normalizeOrZero(offset);
        float distance_squared = max(dot(offset, offset), min_distance_squared);
        float attenuation = coneFactor(light, to_light) / distance_squared;
        if (int(i) == scene.shadow_options.y && attenuation > 0.0) {
            attenuation *= shadowVisibility(spot_shadow_map, scene.spot_view_projection);
        }
        vec3 radiance = light.color.rgb * (light.color.a * attenuation);
        color += blinnPhong(normal, to_view, to_light, albedo, specular_color, radiance);
    }

    out_color = vec4(color + emissive, 1.0);
}
