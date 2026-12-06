#include "lab3_textures.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace lab3 {
namespace {

using graphics::internal::context;

VkCommandPool upload_pool = VK_NULL_HANDLE;
VkCommandBuffer upload_command = VK_NULL_HANDLE;

bool check(VkResult result, const char* operation) {
	if (result == VK_SUCCESS) return true;
	std::cerr << operation << " failed (VkResult " << result << ")\n";
	return false;
}

struct StagingBuffer {
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;

	~StagingBuffer() {
		if (buffer) vmaDestroyBuffer(context.allocator, buffer, allocation);
	}

	bool fill(const void* data, VkDeviceSize bytes) {
		if (!data || bytes == 0 || bytes > (std::numeric_limits<std::size_t>::max)()) return false;
		const VkBufferCreateInfo info = {
			.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
			.size = bytes,
			.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
			.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		};
		const VmaAllocationCreateInfo memory = {
			.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
			.usage = VMA_MEMORY_USAGE_AUTO,
		};
		VmaAllocationInfo result{};
		if (!check(vmaCreateBuffer(context.allocator, &info, &memory, &buffer, &allocation, &result),
				"Create staging buffer")) return false;
		std::memcpy(result.pMappedData, data, static_cast<std::size_t>(bytes));
		return check(vmaFlushAllocation(context.allocator, allocation, 0, bytes), "Flush staging buffer");
	}
};

constexpr VmaAllocationCreateInfo device_memory = {
	.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
	.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
};

template <class RecordCommands>
bool submitUpload(RecordCommands record) {
	if (!upload_command) return false;
	if (!check(vkResetCommandBuffer(upload_command, 0), "Reset upload command buffer")) return false;
	const VkCommandBufferBeginInfo begin = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};
	if (!check(vkBeginCommandBuffer(upload_command, &begin), "Begin upload commands")) return false;
	record(upload_command);
	if (!check(vkEndCommandBuffer(upload_command), "End upload commands")) return false;
	const VkSubmitInfo submit = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.commandBufferCount = 1,
		.pCommandBuffers = &upload_command,
	};
	if (!check(vkQueueSubmit(context.graphics_queue, 1, &submit, VK_NULL_HANDLE), "Submit upload")) return false;
	// Keep the staging allocation alive until the copy has completed.
	return check(vkQueueWaitIdle(context.graphics_queue), "Wait for upload");
}

constexpr VkImageUsageFlags texture_usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
constexpr VkImageSubresourceRange color_subresource = {
	.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1,
};

bool uploadTexture(const stbi_uc* rgba, uint32_t width, uint32_t height, VkFormat format, Texture& out) {
	if (format != VK_FORMAT_R8G8B8A8_SRGB && format != VK_FORMAT_R8G8B8A8_UNORM) {
		std::cerr << "Texture upload requires a four-channel RGBA8 image format\n";
		return false;
	}
	VkImageFormatProperties limits{};
	if (!check(vkGetPhysicalDeviceImageFormatProperties(context.physical_device, format, VK_IMAGE_TYPE_2D,
			VK_IMAGE_TILING_OPTIMAL, texture_usage, 0, &limits), "Check sampled image support")) return false;
	if (width == 0 || height == 0 || width > limits.maxExtent.width || height > limits.maxExtent.height) {
		std::cerr << "Texture size exceeds the device's 2D image limits\n";
		return false;
	}
	StagingBuffer staging;
	const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * STBI_rgb_alpha;
	if (!staging.fill(rgba, bytes)) return false;

	Texture texture;
	const VkImageCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = format,
		.extent = {width, height, 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = texture_usage,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	if (!check(vmaCreateImage(context.allocator, &info, &device_memory, &texture.image, &texture.allocation,
			nullptr), "Create sampled image")) return false;

	const bool uploaded = submitUpload([&](VkCommandBuffer command) {
		VkImageMemoryBarrier barrier = {
			.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
			.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
			.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.image = texture.image,
			.subresourceRange = color_subresource,
		};
		vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &barrier);
		const VkBufferImageCopy region = {
			.imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
			.imageExtent = {width, height, 1},
		};
		vkCmdCopyBufferToImage(command, staging.buffer, texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			1, &region);
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
		barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &barrier);
	});
	if (!uploaded) {
		destroyTexture(texture);
		return false;
	}

	const VkImageViewCreateInfo view_info = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = texture.image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = format,
		.subresourceRange = color_subresource,
	};
	if (!check(vkCreateImageView(context.device, &view_info, nullptr, &texture.view), "Create sampled image view")) {
		destroyTexture(texture);
		return false;
	}
	out = texture;
	return true;
}

} // namespace

bool initializeUploads() {
	const VkCommandPoolCreateInfo pool_info = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = context.graphics_queue_index,
	};
	if (!check(vkCreateCommandPool(context.device, &pool_info, nullptr, &upload_pool), "Create upload pool"))
		return false;
	const VkCommandBufferAllocateInfo command_info = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = upload_pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};
	if (!check(vkAllocateCommandBuffers(context.device, &command_info, &upload_command),
			"Allocate upload command buffer")) {
		shutdownUploads();
		return false;
	}
	return true;
}

void shutdownUploads() {
	if (upload_pool) vkDestroyCommandPool(context.device, upload_pool, nullptr);
	upload_pool = VK_NULL_HANDLE;
	upload_command = VK_NULL_HANDLE;
}

bool createTexture(const char* path, VkFormat format, Texture& out) {
	int width = 0;
	int height = 0;
	std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
		stbi_load(path, &width, &height, nullptr, STBI_rgb_alpha), stbi_image_free);
	if (!pixels) {
		const char* reason = stbi_failure_reason();
		std::cerr << "Cannot load texture '" << path << "': " << (reason ? reason : "unknown error") << '\n';
		return false;
	}
	return uploadTexture(pixels.get(), static_cast<uint32_t>(width), static_cast<uint32_t>(height), format, out);
}

bool createBlackTexture(Texture& out) {
	constexpr stbi_uc black[] = {0, 0, 0, 255};
	return uploadTexture(black, 1, 1, VK_FORMAT_R8G8B8A8_SRGB, out);
}

void destroyTexture(Texture& texture) {
	if (texture.view) vkDestroyImageView(context.device, texture.view, nullptr);
	if (texture.image) vmaDestroyImage(context.allocator, texture.image, texture.allocation);
	texture = {};
}

bool createSampler(VkSampler& out) {
	const VkSamplerCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.magFilter = VK_FILTER_LINEAR,
		.minFilter = VK_FILTER_LINEAR,
		.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT,
	};
	return check(vkCreateSampler(context.device, &info, nullptr, &out), "Create texture sampler");
}

bool uploadBuffer(const void* data, VkDeviceSize bytes, VkBufferUsageFlags usage,
		VkBuffer& out, VmaAllocation& allocation) {
	constexpr VkBufferUsageFlags mesh_usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
	if (!(usage & mesh_usage) || (usage & ~mesh_usage)) return false;
	StagingBuffer staging;
	if (!staging.fill(data, bytes)) return false;

	const VkBufferCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = bytes,
		.usage = usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	};
	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation buffer_memory = VK_NULL_HANDLE;
	if (!check(vmaCreateBuffer(context.allocator, &info, &device_memory, &buffer, &buffer_memory, nullptr),
			"Create device-local mesh buffer")) return false;

	const bool uploaded = submitUpload([&](VkCommandBuffer command) {
		const VkBufferCopy copy = {.size = bytes};
		vkCmdCopyBuffer(command, staging.buffer, buffer, 1, &copy);
		VkAccessFlags read_access = 0;
		if (usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) read_access |= VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
		if (usage & VK_BUFFER_USAGE_INDEX_BUFFER_BIT) read_access |= VK_ACCESS_INDEX_READ_BIT;
		const VkBufferMemoryBarrier barrier = {
			.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
			.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
			.dstAccessMask = read_access,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.buffer = buffer,
			.size = bytes,
		};
		vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
			0, 0, nullptr, 1, &barrier, 0, nullptr);
	});
	if (!uploaded) {
		vmaDestroyBuffer(context.allocator, buffer, buffer_memory);
		return false;
	}
	out = buffer;
	allocation = buffer_memory;
	return true;
}

} // namespace lab3
