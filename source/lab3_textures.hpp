#pragma once

#include "graphics_internal.hpp"

namespace lab3 {

struct Texture {
	VkImage image = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
};

bool initializeUploads();
void shutdownUploads();

bool createTexture(const char* path, VkFormat format, Texture& out);
bool createBlackTexture(Texture& out);
void destroyTexture(Texture& texture);
bool createSampler(VkSampler& out);

// Upload a static index buffer, vertex buffer, or both.
bool uploadBuffer(const void* data, VkDeviceSize bytes, VkBufferUsageFlags usage,
	VkBuffer& out, VmaAllocation& allocation);

} // namespace lab3
