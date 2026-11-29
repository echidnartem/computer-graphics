#pragma once

#include "lab2_controls.hpp"

#include <cmath>
#include <cstddef>
#include <vector>

namespace lab2 {

struct MarkerVertex {
	Vec3 position;
	Vec3 color;
};

inline constexpr std::size_t cube_vertex_count = 36;
inline constexpr std::size_t cone_segments = 32;
inline constexpr std::size_t cone_side_count = 4;
inline constexpr std::size_t cone_vertex_count = 2 * (cone_segments + cone_side_count + 1);

inline void appendCube(std::vector<MarkerVertex>& destination, Vec3 center, Vec3 color) {
	constexpr float half_size = 0.11f;
	constexpr Vec3 corners[] = {
		{-half_size, -half_size, -half_size}, {half_size, -half_size, -half_size},
		{half_size, half_size, -half_size}, {-half_size, half_size, -half_size},
		{-half_size, -half_size, half_size}, {half_size, -half_size, half_size},
		{half_size, half_size, half_size}, {-half_size, half_size, half_size},
	};
	constexpr unsigned indices[cube_vertex_count] = {
		0, 2, 1, 0, 3, 2,
		4, 5, 6, 4, 6, 7,
		0, 4, 7, 0, 7, 3,
		1, 2, 6, 1, 6, 5,
		0, 1, 5, 0, 5, 4,
		3, 7, 6, 3, 6, 2,
	};
	for (unsigned index : indices) {
		const Vec3 corner = corners[index];
		destination.push_back({{center.x + corner.x, center.y + corner.y, center.z + corner.z}, color});
	}
}

inline void appendCone(std::vector<MarkerVertex>& destination, const SpotLight& light) {
	constexpr float ray_length = 1.55f;
	constexpr Vec3 white{1.0f, 1.0f, 1.0f};
	const Vec3 axis = normalized(light.direction);
	const Vec3 reference = std::abs(axis.y) < 0.95f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
	const Vec3 tangent = normalized(cross(axis, reference));
	const Vec3 bitangent = cross(axis, tangent);
	const float half_angle = light.outer_angle * radians_per_degree;
	const float radius = ray_length * std::sin(half_angle);
	const float depth = ray_length * std::cos(half_angle);
	const Vec3 center{light.position.x + axis.x * depth,
		light.position.y + axis.y * depth, light.position.z + axis.z * depth};
	const auto ring_point = [&](std::size_t index) {
		const float azimuth = 360.0f * radians_per_degree * static_cast<float>(index) /
			static_cast<float>(cone_segments);
		const float x = radius * std::cos(azimuth);
		const float y = radius * std::sin(azimuth);
		return Vec3{center.x + tangent.x * x + bitangent.x * y,
			center.y + tangent.y * x + bitangent.y * y, center.z + tangent.z * x + bitangent.z * y};
	};
	const auto append_line = [&](Vec3 start, Vec3 end) {
		destination.push_back({start, white});
		destination.push_back({end, white});
	};
	for (std::size_t i = 0; i < cone_segments; ++i) {
		const Vec3 start = ring_point(i);
		append_line(start, ring_point((i + 1) % cone_segments));
		if (i % (cone_segments / cone_side_count) == 0) {
			append_line(light.position, start);
		}
	}
	append_line(light.position, {light.position.x + axis.x * ray_length,
		light.position.y + axis.y * ray_length, light.position.z + axis.z * ray_length});
}

} // namespace lab2
