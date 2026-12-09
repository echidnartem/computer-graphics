#pragma once

#include "graphics_internal.hpp"

#include <array>
#include <cstdint>

namespace lab4 {

inline constexpr uint32_t shadow_resolution = 2048;
inline constexpr uint32_t sun_shadow_index = 0;
inline constexpr uint32_t spot_shadow_index = 1;
inline constexpr uint32_t shadow_map_count = 2;

class ShadowMaps {
public:
	ShadowMaps() = default;
	ShadowMaps(const ShadowMaps&) = delete;
	ShadowMaps& operator=(const ShadowMaps&) = delete;

	bool initialize(uint32_t vertex_stride, VkShaderModule shader);
	void shutdown();
	[[nodiscard]] VkDescriptorImageInfo descriptor(uint32_t index) const;

	// Record both passes before the color pass, once per submitted frame.
	void begin(VkCommandBuffer cmd, uint32_t index, float constant_bias, float slope_bias);
	void draw(VkCommandBuffer cmd, const float* column_major_mvp, uint32_t index_count,
		uint32_t first_index, int32_t vertex_offset) const;
	void end(VkCommandBuffer cmd, uint32_t index);

private:
	struct DepthMap {
		VkImage image = VK_NULL_HANDLE;
		VmaAllocation allocation = VK_NULL_HANDLE;
		VkImageView view = VK_NULL_HANDLE;
		bool has_been_rendered = false;
	};

	bool createImage(DepthMap& map);
	bool createCompareSampler();
	bool createPipeline(uint32_t vertex_stride, VkShaderModule shader);

	std::array<DepthMap, shadow_map_count> maps_{};
	VkFormat format_ = VK_FORMAT_UNDEFINED;
	VkSampler sampler_ = VK_NULL_HANDLE;
	VkPipelineLayout layout_ = VK_NULL_HANDLE;
	VkPipeline pipeline_ = VK_NULL_HANDLE;
};

} // namespace lab4
