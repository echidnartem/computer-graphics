#include "lab4_shadows.hpp"

#include <cassert>
#include <iostream>
#include <iterator>

namespace lab4 {
namespace {

using graphics::internal::context;

constexpr VkExtent2D map_extent{shadow_resolution, shadow_resolution};
constexpr VkImageUsageFlags map_usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr VkImageSubresourceRange depth_range = {
	.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
	.levelCount = 1,
	.layerCount = 1,
};
constexpr VkPipelineStageFlags depth_stages = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
	VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
constexpr VkImageLayout attachment_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
constexpr VkImageLayout sampled_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
constexpr uint32_t matrix_bytes = 16 * sizeof(float);

bool check(VkResult result, const char* operation) {
	if (result == VK_SUCCESS) return true;
	std::cerr << operation << " failed (VkResult " << result << ")\n";
	return false;
}

VkFormat selectFormat() {
	constexpr VkFormat candidates[] = {VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM};
	constexpr VkFormatFeatureFlags2 required = VK_FORMAT_FEATURE_2_DEPTH_STENCIL_ATTACHMENT_BIT |
		VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_DEPTH_COMPARISON_BIT;
	for (VkFormat format : candidates) {
		VkFormatProperties3 features{.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3};
		VkFormatProperties2 properties{.sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, .pNext = &features};
		vkGetPhysicalDeviceFormatProperties2(context.physical_device, format, &properties);
		if ((features.optimalTilingFeatures & required) != required) continue;

		VkImageFormatProperties image_properties{};
		if (vkGetPhysicalDeviceImageFormatProperties(context.physical_device, format, VK_IMAGE_TYPE_2D,
				VK_IMAGE_TILING_OPTIMAL, map_usage, 0, &image_properties) == VK_SUCCESS &&
			image_properties.maxExtent.width >= shadow_resolution &&
			image_properties.maxExtent.height >= shadow_resolution) {
			return format;
		}
	}
	return VK_FORMAT_UNDEFINED;
}

void transitionDepth(VkCommandBuffer cmd, VkImage image,
		VkImageLayout old_layout, VkImageLayout new_layout,
		VkPipelineStageFlags source_stage, VkPipelineStageFlags destination_stage,
		VkAccessFlags source_access, VkAccessFlags destination_access) {
	const VkImageMemoryBarrier barrier = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.srcAccessMask = source_access,
		.dstAccessMask = destination_access,
		.oldLayout = old_layout,
		.newLayout = new_layout,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = image,
		.subresourceRange = depth_range,
	};
	vkCmdPipelineBarrier(cmd, source_stage, destination_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

} // namespace

bool ShadowMaps::initialize(uint32_t vertex_stride, VkShaderModule shader) {
	format_ = selectFormat();
	if (format_ == VK_FORMAT_UNDEFINED) {
		std::cerr << "No depth format supports both shadow rendering and comparison sampling\n";
		return false;
	}
	for (DepthMap& map : maps_) {
		if (!createImage(map)) {
			shutdown();
			return false;
		}
	}
	if (!createCompareSampler() || !createPipeline(vertex_stride, shader)) {
		shutdown();
		return false;
	}
	return true;
}

void ShadowMaps::shutdown() {
	if (pipeline_) vkDestroyPipeline(context.device, pipeline_, nullptr);
	if (layout_) vkDestroyPipelineLayout(context.device, layout_, nullptr);
	if (sampler_) vkDestroySampler(context.device, sampler_, nullptr);
	for (DepthMap& map : maps_) {
		if (map.view) vkDestroyImageView(context.device, map.view, nullptr);
		if (map.image) vmaDestroyImage(context.allocator, map.image, map.allocation);
		map = {};
	}
	format_ = VK_FORMAT_UNDEFINED;
	pipeline_ = VK_NULL_HANDLE;
	layout_ = VK_NULL_HANDLE;
	sampler_ = VK_NULL_HANDLE;
}

bool ShadowMaps::createImage(DepthMap& map) {
	const VkImageCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = format_,
		.extent = {map_extent.width, map_extent.height, 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = map_usage,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	const VmaAllocationCreateInfo memory = {
		.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
		.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
	};
	if (!check(vmaCreateImage(context.allocator, &info, &memory, &map.image, &map.allocation, nullptr),
			"Create shadow map image")) return false;

	const VkImageViewCreateInfo view = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = map.image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = format_,
		.subresourceRange = depth_range,
	};
	return check(vkCreateImageView(context.device, &view, nullptr, &map.view), "Create depth-only image view");
}

bool ShadowMaps::createCompareSampler() {
	const VkSamplerCreateInfo sampler = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.magFilter = VK_FILTER_NEAREST,
		.minFilter = VK_FILTER_NEAREST,
		.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
		.compareEnable = VK_TRUE,
		.compareOp = VK_COMPARE_OP_LESS,
		.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE,
	};
	return check(vkCreateSampler(context.device, &sampler, nullptr, &sampler_), "Create shadow comparison sampler");
}

bool ShadowMaps::createPipeline(uint32_t vertex_stride, VkShaderModule shader) {
	const VkPushConstantRange mvp = {.stageFlags = VK_SHADER_STAGE_VERTEX_BIT, .size = matrix_bytes};
	const VkPipelineLayoutCreateInfo layout = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.pushConstantRangeCount = 1,
		.pPushConstantRanges = &mvp,
	};
	if (!check(vkCreatePipelineLayout(context.device, &layout, nullptr, &layout_), "Create shadow pipeline layout"))
		return false;

	const VkPipelineShaderStageCreateInfo stage = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		.stage = VK_SHADER_STAGE_VERTEX_BIT,
		.module = shader,
		.pName = "main",
	};
	const VkVertexInputBindingDescription binding = {.stride = vertex_stride, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
	const VkVertexInputAttributeDescription attribute = {.format = VK_FORMAT_R32G32B32_SFLOAT};
	const VkPipelineVertexInputStateCreateInfo vertex_input = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		.vertexBindingDescriptionCount = 1,
		.pVertexBindingDescriptions = &binding,
		.vertexAttributeDescriptionCount = 1,
		.pVertexAttributeDescriptions = &attribute,
	};
	const VkPipelineInputAssemblyStateCreateInfo assembly = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	};
	const VkPipelineViewportStateCreateInfo viewport = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1,
		.scissorCount = 1,
	};
	const VkPipelineRasterizationStateCreateInfo rasterization = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL,
		.cullMode = VK_CULL_MODE_NONE,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
		.depthBiasEnable = VK_TRUE,
		.lineWidth = 1.0f,
	};
	const VkPipelineMultisampleStateCreateInfo samples = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
	};
	const VkPipelineDepthStencilStateCreateInfo depth = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
		.depthTestEnable = VK_TRUE,
		.depthWriteEnable = VK_TRUE,
		.depthCompareOp = VK_COMPARE_OP_LESS,
	};
	const VkPipelineColorBlendStateCreateInfo blend = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
	};
	constexpr VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS};
	const VkPipelineDynamicStateCreateInfo dynamic = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
		.dynamicStateCount = static_cast<uint32_t>(std::size(dynamic_states)),
		.pDynamicStates = dynamic_states,
	};
	const VkPipelineRenderingCreateInfo rendering = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
		.depthAttachmentFormat = format_,
	};
	const VkGraphicsPipelineCreateInfo pipeline = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.pNext = &rendering,
		.stageCount = 1,
		.pStages = &stage,
		.pVertexInputState = &vertex_input,
		.pInputAssemblyState = &assembly,
		.pViewportState = &viewport,
		.pRasterizationState = &rasterization,
		.pMultisampleState = &samples,
		.pDepthStencilState = &depth,
		.pColorBlendState = &blend,
		.pDynamicState = &dynamic,
		.layout = layout_,
	};
	const VkResult result = vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &pipeline_);
	return check(result, "Create dynamic depth-only pipeline");
}

VkDescriptorImageInfo ShadowMaps::descriptor(uint32_t index) const {
	assert(index < shadow_map_count);
	return {.sampler = sampler_, .imageView = maps_[index].view, .imageLayout = sampled_layout};
}

void ShadowMaps::begin(VkCommandBuffer cmd, uint32_t index, float constant_bias, float slope_bias) {
	assert(index < shadow_map_count);
	const DepthMap& map = maps_[index];
	// The previous frame sampled the map in its lighting fragment shader.
	transitionDepth(cmd, map.image, map.has_been_rendered ? sampled_layout : VK_IMAGE_LAYOUT_UNDEFINED,
		attachment_layout, map.has_been_rendered ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
		depth_stages, map.has_been_rendered ? VK_ACCESS_SHADER_READ_BIT : 0,
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
	const VkRenderingAttachmentInfo attachment = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
		.imageView = map.view,
		.imageLayout = attachment_layout,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.clearValue = {.depthStencil = {1.0f, 0}},
	};
	const VkRect2D area = {.extent = map_extent};
	const VkRenderingInfo rendering = {
		.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
		.renderArea = area,
		.layerCount = 1,
		.pDepthAttachment = &attachment,
	};
	vkCmdBeginRendering(cmd, &rendering);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
	const VkViewport viewport = {
		.width = static_cast<float>(map_extent.width),
		.height = static_cast<float>(map_extent.height),
		.minDepth = 0.0f,
		.maxDepth = 1.0f,
	};
	vkCmdSetViewport(cmd, 0, 1, &viewport);
	vkCmdSetScissor(cmd, 0, 1, &area);
	vkCmdSetDepthBias(cmd, constant_bias, 0.0f, slope_bias);
}

void ShadowMaps::draw(VkCommandBuffer cmd, const float* column_major_mvp, uint32_t index_count,
		uint32_t first_index, int32_t vertex_offset) const {
	vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_VERTEX_BIT, 0, matrix_bytes, column_major_mvp);
	vkCmdDrawIndexed(cmd, index_count, 1, first_index, vertex_offset, 0);
}

void ShadowMaps::end(VkCommandBuffer cmd, uint32_t index) {
	assert(index < shadow_map_count);
	DepthMap& map = maps_[index];
	vkCmdEndRendering(cmd);
	// Include both possible stages for depth writes, including the loadOp clear.
	transitionDepth(cmd, map.image, attachment_layout, sampled_layout, depth_stages,
		VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
	map.has_been_rendered = true;
}

} // namespace lab4
