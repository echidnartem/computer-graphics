#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include "lab2_controls.hpp"

namespace lab4 {

struct ShadowSettings {
	bool sun_enabled = true;
	bool spot_enabled = true;
	int spot_index = 0;
	float sun_half_extent = 6.0f;
	float constant_bias = 2.0f;
	float slope_bias = 1.5f;
	int pcf_radius = 1;
};

inline lab2::Mat4 lookAt(lab2::Vec3 eye, lab2::Vec3 direction) {
	const lab2::Vec3 forward = lab2::normalized(direction);
	// A vertical light needs a reference axis other than world up.
	const lab2::Vec3 reference = std::abs(forward.y) > 0.999f
		? lab2::Vec3{0.0f, 0.0f, 1.0f}
		: lab2::Vec3{0.0f, 1.0f, 0.0f};
	const lab2::Vec3 right = lab2::normalized(lab2::cross(forward, reference));
	const lab2::Vec3 up = lab2::cross(right, forward);
	return {{
		right.x, up.x, -forward.x, 0.0f,
		right.y, up.y, -forward.y, 0.0f,
		right.z, up.z, -forward.z, 0.0f,
		-lab2::dot(right, eye), -lab2::dot(up, eye), lab2::dot(forward, eye), 1.0f,
	}};
}

inline void drawShadowControls(ShadowSettings& settings, const std::vector<lab2::SpotLight>& spots) {
	const int spot_count = static_cast<int>(spots.size());
	settings.spot_index = spots.empty() ? -1 : std::clamp(settings.spot_index, 0, spot_count - 1);
	if (!ImGui::CollapsingHeader("Shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
		return;
	}

	ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.48f);
	ImGui::Checkbox("Directional shadow", &settings.sun_enabled);
	ImGui::BeginDisabled(!settings.sun_enabled);
	ImGui::SliderFloat("Directional half extent", &settings.sun_half_extent, 2.0f, 20.0f,
		"%.1f", ImGuiSliderFlags_AlwaysClamp);
	ImGui::SetItemTooltip("Half the width and height of the directional light's shadow volume.");
	ImGui::EndDisabled();

	ImGui::Checkbox("Spotlight shadow", &settings.spot_enabled);
	ImGui::BeginDisabled(!settings.spot_enabled || spots.empty());
	char label[32] = "No spotlights";
	if (!spots.empty()) {
		std::snprintf(label, sizeof(label), "Spotlight %d", settings.spot_index + 1);
	}
	if (ImGui::BeginCombo("Casting spotlight", label)) {
		for (int i = 0; i < spot_count; ++i) {
			std::snprintf(label, sizeof(label), "Spotlight %d", i + 1);
			const bool selected = settings.spot_index == i;
			if (ImGui::Selectable(label, selected)) {
				settings.spot_index = i;
			}
			if (selected) {
				ImGui::SetItemDefaultFocus();
			}
		}
		ImGui::EndCombo();
	}
	ImGui::EndDisabled();

	ImGui::SliderFloat("Constant depth bias", &settings.constant_bias, 0.0f, 16.0f,
		"%.2f", ImGuiSliderFlags_AlwaysClamp);
	ImGui::SliderFloat("Slope depth bias", &settings.slope_bias, 0.0f, 5.0f,
		"%.2f", ImGuiSliderFlags_AlwaysClamp);
	ImGui::SliderInt("PCF radius", &settings.pcf_radius, 0, 2, "%d texels", ImGuiSliderFlags_AlwaysClamp);
	ImGui::SetItemTooltip("0: one depth comparison. 1: average a 3 by 3 neighborhood.");
	if (ImGui::Button("Reset shadows")) {
		settings = {};
		settings.spot_index = spots.empty() ? -1 : 0;
	}
	ImGui::PopItemWidth();
}

} // namespace lab4
