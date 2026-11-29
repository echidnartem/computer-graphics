#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include <imgui.h>

namespace lab2 {

inline constexpr float radians_per_degree = 0.01745329251994329577f;

struct Vec3 { float x, y, z; };
struct Mat4 { std::array<float, 16> data{}; };

struct Camera {
	Vec3 position{0.0f, 1.8f, 8.0f};
	float yaw = 0.0f;
	float pitch = -10.0f;
	float roll = 0.0f;
	float fov = 60.0f;
};

struct PointLight {
	Vec3 position{-2.2f, 1.35f, 1.6f};
	std::array<float, 3> color{1.0f, 0.57f, 0.32f};
	float intensity = 7.0f;
};

struct SpotLight {
	Vec3 position{2.5f, 2.3f, 1.6f};
	std::array<float, 3> color{0.45f, 0.68f, 1.0f};
	float intensity = 14.0f;
	Vec3 direction{-0.55f, -0.76f, -0.55f};
	float inner_angle = 14.0f;
	float outer_angle = 27.0f;
};

struct SceneControls {
	Camera camera;
	std::array<float, 3> ambient_color{0.72f, 0.80f, 1.0f};
	float ambient_intensity = 0.16f;
	Vec3 directional_direction{-0.35f, -0.85f, -0.45f};
	std::array<float, 3> directional_color{1.0f, 0.96f, 0.88f};
	float directional_intensity = 0.42f;
	std::vector<PointLight> points{PointLight{}};
	std::vector<SpotLight> spots{SpotLight{}};
	bool show_markers = true;
};

inline float dot(Vec3 a, Vec3 b) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(Vec3 a, Vec3 b) {
	return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

inline Vec3 normalized(Vec3 value, Vec3 fallback = {0.0f, -1.0f, 0.0f}) {
	const float length_squared = dot(value, value);
	if (!(length_squared > 1.0e-8f) || !std::isfinite(length_squared)) {
		return fallback;
	}
	const float inverse_length = 1.0f / std::sqrt(length_squared);
	return {value.x * inverse_length, value.y * inverse_length, value.z * inverse_length};
}

inline Vec3 cameraForward(const Camera& camera) {
	const float yaw = camera.yaw * radians_per_degree;
	const float pitch = camera.pitch * radians_per_degree;
	return {std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
}

namespace detail {

inline Vec3 horizontalRight(const Camera& camera) {
	const float yaw = camera.yaw * radians_per_degree;
	return {std::cos(yaw), 0.0f, std::sin(yaw)};
}

inline void drawVec3(const char* label, Vec3& value, float step, float min = 0.0f, float max = 0.0f) {
	float components[] = {value.x, value.y, value.z};
	if (ImGui::DragFloat3(label, components, step, min, max, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
		value = {components[0], components[1], components[2]};
	}
}

} // namespace detail

inline void updateCameraInput(Camera& camera, float delta_time) {
	const ImGuiIO& io = ImGui::GetIO();
	static bool rotating = false;
	if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
		rotating = !io.WantCaptureMouse;
	}
	if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
		rotating = false;
	}
	if (rotating) {
		camera.yaw = std::remainder(camera.yaw + io.MouseDelta.x * 0.2f, 360.0f);
		camera.pitch = std::clamp(camera.pitch - io.MouseDelta.y * 0.2f, -89.0f, 89.0f);
	}
	if (io.WantCaptureKeyboard || ImGui::IsAnyItemActive() || io.KeyCtrl || io.KeyAlt || io.KeySuper) {
		return;
	}
	const float forward_motion = float(ImGui::IsKeyDown(ImGuiKey_W)) - float(ImGui::IsKeyDown(ImGuiKey_S));
	const float side_motion = float(ImGui::IsKeyDown(ImGuiKey_D)) - float(ImGui::IsKeyDown(ImGuiKey_A));
	const float up_motion = float(ImGui::IsKeyDown(ImGuiKey_E)) - float(ImGui::IsKeyDown(ImGuiKey_Q));
	const Vec3 forward = cameraForward(camera);
	const Vec3 side = detail::horizontalRight(camera);
	const Vec3 direction = normalized({
		forward.x * forward_motion + side.x * side_motion,
		forward.y * forward_motion + up_motion,
		forward.z * forward_motion + side.z * side_motion,
	}, {});
	const float distance = (io.KeyShift ? 7.0f : 3.0f) * std::clamp(delta_time, 0.0f, 0.1f);
	camera.position.x += direction.x * distance;
	camera.position.y += direction.y * distance;
	camera.position.z += direction.z * distance;
}

namespace detail {

template<typename Light>
inline void drawLightList(const char* label, std::vector<Light>& lights, std::size_t limit) {
	if (!ImGui::TreeNode(label, "%s (%zu)", label, lights.size())) {
		return;
	}
	ImGui::BeginDisabled(lights.size() >= limit);
	if (ImGui::Button("Add light")) {
		Light light;
		light.position.z += 0.75f * static_cast<float>(lights.size() % 5);
		lights.push_back(light);
	}
	ImGui::EndDisabled();
	std::size_t removed_index = lights.size();
	for (std::size_t i = 0; i < lights.size(); ++i) {
		ImGui::PushID(static_cast<int>(i));
		if (ImGui::TreeNode("light", "Light %zu", i + 1)) {
			Light& light = lights[i];
			drawVec3("Position XYZ", light.position, 0.05f);
			ImGui::ColorEdit3("Color", light.color.data());
			ImGui::DragFloat("Intensity", &light.intensity, 0.1f, 0.0f, 100.0f,
				"%.2f", ImGuiSliderFlags_AlwaysClamp);
			if constexpr (requires { light.direction; }) {
				drawVec3("Direction XYZ", light.direction, 0.01f, -1.0f, 1.0f);
				ImGui::SetItemTooltip("Direction the light shines in. The shader uses a unit vector.");
				if (ImGui::SliderFloat("Inner half-angle", &light.inner_angle, 0.0f, 85.0f,
					"%.1f deg", ImGuiSliderFlags_AlwaysClamp)) {
					light.outer_angle = std::max(light.outer_angle, light.inner_angle);
				}
				if (ImGui::SliderFloat("Outer half-angle", &light.outer_angle, 0.0f, 85.0f,
					"%.1f deg", ImGuiSliderFlags_AlwaysClamp)) {
					light.inner_angle = std::min(light.inner_angle, light.outer_angle);
				}
			}
			if (ImGui::Button("Remove light")) {
				removed_index = i;
			}
			ImGui::TreePop();
		}
		ImGui::PopID();
	}
	if (removed_index < lights.size()) {
		lights.erase(lights.begin() + static_cast<std::ptrdiff_t>(removed_index));
	}
	ImGui::TreePop();
}

} // namespace detail

inline Mat4 viewMatrix(const Camera& camera) {
	const Vec3 forward = cameraForward(camera);
	const Vec3 horizontal = detail::horizontalRight(camera);
	const Vec3 level_up = cross(horizontal, forward);
	const float roll = camera.roll * radians_per_degree;
	const float c = std::cos(roll);
	const float s = std::sin(roll);
	const Vec3 right{horizontal.x * c + level_up.x * s, horizontal.y * c + level_up.y * s,
		horizontal.z * c + level_up.z * s};
	const Vec3 up = cross(right, forward);
	return {{
		right.x, up.x, -forward.x, 0.0f,
		right.y, up.y, -forward.y, 0.0f,
		right.z, up.z, -forward.z, 0.0f,
		-dot(right, camera.position), -dot(up, camera.position), dot(forward, camera.position), 1.0f,
	}};
}

inline void drawCameraControls(Camera& camera, bool perspective) {
	if (!ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
		return;
	}
	detail::drawVec3("Position XYZ", camera.position, 0.05f);
	ImGui::SliderFloat("Yaw", &camera.yaw, -180.0f, 180.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
	ImGui::SliderFloat("Pitch", &camera.pitch, -89.0f, 89.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
	ImGui::SliderFloat("Roll", &camera.roll, -180.0f, 180.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
	ImGui::BeginDisabled(!perspective);
	ImGui::SliderFloat("Vertical FOV", &camera.fov, 20.0f, 120.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
	ImGui::EndDisabled();
	if (ImGui::Button("Reset camera")) {
		camera = {};
	}
	ImGui::TextUnformatted("WASD / Q-E to move. Right-drag to look.");
}

inline void drawLightingControls(SceneControls& scene, std::size_t max_points, std::size_t max_spots) {
	if (!ImGui::CollapsingHeader("Lighting", ImGuiTreeNodeFlags_DefaultOpen)) {
		return;
	}
	ImGui::Checkbox("Show light markers and cones", &scene.show_markers);
	if (ImGui::TreeNode("Ambient")) {
		ImGui::ColorEdit3("Color", scene.ambient_color.data());
		ImGui::SliderFloat("Intensity", &scene.ambient_intensity, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("Directional light")) {
		detail::drawVec3("Direction XYZ", scene.directional_direction, 0.01f, -1.0f, 1.0f);
		ImGui::SetItemTooltip("Direction the light shines in. The shader uses a unit vector.");
		ImGui::ColorEdit3("Color", scene.directional_color.data());
		ImGui::SliderFloat("Intensity", &scene.directional_intensity, 0.0f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::TreePop();
	}
	detail::drawLightList("Point lights", scene.points, max_points);
	detail::drawLightList("Spotlights", scene.spots, max_spots);
	if (ImGui::Button("Reset lighting")) {
		scene = SceneControls{.camera = scene.camera, .show_markers = scene.show_markers};
	}
}

} // namespace lab2
