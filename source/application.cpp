#include "application.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <vector>

#include <imgui.h>

#include "lab2_controls.hpp"
#include "lab2_markers.hpp"
#include "lab3_textures.hpp"
#include "lab4_controls.hpp"
#include "lab4_shadows.hpp"

namespace application {
namespace {

constexpr float pi = 3.14159265358979323846f;
constexpr uint32_t octahedron_count = 2;
constexpr uint32_t object_count = octahedron_count + 1;

using lab2::Mat4;
using lab2::Vec3;
using UV = std::array<float, 2>;
struct Vertex { Vec3 position; UV uv; Vec3 normal; };

struct Transform {
	Vec3 position{};
	Vec3 rotation{}; // Degrees are convenient for the UI.
	Vec3 scale{1.0f, 1.0f, 1.0f};
};

using Vec4 = std::array<float, 4>;

struct alignas(16) SceneUniforms {
	Mat4 view_projection;
	Vec4 camera_position;
	Vec4 camera_forward;
	Vec4 ambient;
	Vec4 directional_direction;
	Vec4 directional_color;
	Mat4 sun_view_projection;
	Mat4 spot_view_projection;
	std::array<int32_t, 4> shadow_options;
};

struct alignas(16) ModelUniforms {
	Mat4 model;
	Mat4 normal_matrix;
	Vec4 specular;
};

struct SamplingConstants {
	float time;
	uint32_t flags;
};

struct alignas(16) GpuPointLight {
	Vec4 position;
	Vec4 color;
};

struct alignas(16) GpuSpotLight {
	Vec4 position;
	Vec4 color;
	Vec4 direction;
	Vec4 cone;
};

struct alignas(16) LightHeader {
	uint32_t count = 0;
	uint32_t padding[3]{};
};

struct Buffer {
	VkBuffer handle = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
	void* mapped = nullptr;
	VkDeviceSize size = 0;
};

struct RenderObject {
	Transform transform;
	std::array<float, 3> specular{0.65f, 0.65f, 0.65f};
	float shininess = 32.0f;
	int material = 0;
	bool animate_sampling = false;
};

struct Material {
	lab3::Texture albedo;
	lab3::Texture specular;
	lab3::Texture emissive;
	VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
};

struct MaterialFiles {
	const char* albedo;
	const char* specular;
	const char* emissive;
};

constexpr const char* material_names[] = {"Glazed ceramic", "Luminous circuit", "Stone tiles"};
constexpr MaterialFiles material_files[] = {
	{"assets/textures/ceramic_albedo.png", "assets/textures/ceramic_specular.png", nullptr},
	{"assets/textures/circuit_albedo.png", "assets/textures/circuit_specular.png", "assets/textures/circuit_emissive.png"},
	{"assets/textures/stone_albedo.png", nullptr, nullptr},
};
constexpr uint32_t material_count = static_cast<uint32_t>(std::size(material_files));
static_assert(std::size(material_names) == material_count);

constexpr std::array<Vec3, 6> octahedron_positions = {{
	{0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {1, 0, 0}, {0, 0, -1}, {-1, 0, 0},
}};

constexpr uint32_t octahedron_index_count = 24;
constexpr uint32_t floor_index_count = 6;
constexpr std::array<uint16_t, octahedron_index_count> octahedron_faces = {{
	0, 2, 3,  0, 3, 4,  0, 4, 5,  0, 5, 2,
	1, 3, 2,  1, 4, 3,  1, 5, 4,  1, 2, 5,
}};
constexpr size_t floor_first_vertex = 2 + 2 * (octahedron_positions.size() - 2);

struct MeshDraw {
	uint32_t index_count;
	uint32_t first_index;
	int32_t vertex_offset;
};

constexpr MeshDraw meshDraw(uint32_t object_index) {
	if (object_index < octahedron_count) return {octahedron_index_count, 0, 0};
	return {floor_index_count, octahedron_index_count, static_cast<int32_t>(floor_first_vertex)};
}

Buffer vertex_buffer;
Buffer index_buffer;
Buffer scene_buffer;
Buffer model_buffer;
Buffer point_buffer;
Buffer spot_buffer;
Buffer marker_buffer;
std::array<RenderObject, object_count> objects;
std::array<Material, material_count> materials;
lab3::Texture black_texture;
VkSampler material_sampler = VK_NULL_HANDLE;
VkDeviceSize model_stride = 0;
VkDescriptorSetLayout scene_layout = VK_NULL_HANDLE;
VkDescriptorSetLayout material_layout = VK_NULL_HANDLE;
VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
VkDescriptorSet scene_set = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
VkPipeline pipeline = VK_NULL_HANDLE;
VkPipeline marker_pipeline = VK_NULL_HANDLE;
VkPipeline cone_pipeline = VK_NULL_HANDLE;

lab2::SceneControls scene;
lab4::ShadowSettings shadow_settings;
lab4::ShadowMaps shadow_maps;
std::array<Mat4, object_count> model_matrices;
std::array<Mat4, lab4::shadow_map_count> light_matrices;
std::array<bool, lab4::shadow_map_count> shadow_active;
VkDeviceSize storage_buffer_limit = 0;
size_t max_points = 0;
size_t max_spots = 0;
std::vector<lab2::MarkerVertex> marker_vertices;
uint32_t cube_vertices = 0;
uint32_t line_vertices = 0;
bool buffer_allocation_failed = false;

bool perspective_projection = true;
bool emissive_preview = false;
float sampling_time = 0.0f;
bool animation_playing = false;
float animation_speed = 0.75f;
float trajectory_radius = 0.75f;
float trajectory_amplitude = 0.45f;
float animation_time = 0.0f;
double previous_time = 0.0;

Mat4 identity() {
	Mat4 result{};
	result.data[0] = result.data[5] = result.data[10] = result.data[15] = 1.0f;
	return result;
}

Mat4 multiply(const Mat4& a, const Mat4& b) {
	Mat4 result{};
	for (uint32_t column = 0; column < 4; ++column)
		for (uint32_t row = 0; row < 4; ++row)
			for (uint32_t k = 0; k < 4; ++k)
				result.data[column * 4 + row] += a.data[k * 4 + row] * b.data[column * 4 + k];
	return result;
}

Mat4 translation(const Vec3& value) {
	Mat4 result = identity();
	result.data[12] = value.x; result.data[13] = value.y; result.data[14] = value.z;
	return result;
}

Mat4 scaling(const Vec3& value) {
	Mat4 result = identity();
	result.data[0] = value.x; result.data[5] = value.y; result.data[10] = value.z;
	return result;
}

Mat4 rotationX(float radians) {
	Mat4 result = identity(); const float c = std::cos(radians); const float s = std::sin(radians);
	result.data[5] = c; result.data[6] = s; result.data[9] = -s; result.data[10] = c;
	return result;
}

Mat4 rotationY(float radians) {
	Mat4 result = identity(); const float c = std::cos(radians); const float s = std::sin(radians);
	result.data[0] = c; result.data[2] = -s; result.data[8] = s; result.data[10] = c;
	return result;
}

Mat4 rotationZ(float radians) {
	Mat4 result = identity(); const float c = std::cos(radians); const float s = std::sin(radians);
	result.data[0] = c; result.data[1] = s; result.data[4] = -s; result.data[5] = c;
	return result;
}

Mat4 perspective(float fov_y, float aspect, float near_plane, float far_plane) {
	Mat4 result{}; const float inverse_tan = 1.0f / std::tan(fov_y * 0.5f);
	result.data[0] = inverse_tan / aspect;
	result.data[5] = -inverse_tan; // Correct framebuffer Y direction for Vulkan.
	result.data[10] = far_plane / (near_plane - far_plane);
	result.data[11] = -1.0f;
	result.data[14] = far_plane * near_plane / (near_plane - far_plane);
	return result;
}

Mat4 orthographic(float half_height, float aspect, float near_plane, float far_plane) {
	Mat4 result = identity();
	result.data[0] = 1.0f / (half_height * aspect);
	result.data[5] = -1.0f / half_height;
	result.data[10] = 1.0f / (near_plane - far_plane);
	result.data[14] = near_plane / (near_plane - far_plane);
	return result;
}

Mat4 objectRotation(const Transform& transform, float animation_rotation) {
	const float rx = transform.rotation.x * pi / 180.0f;
	const float ry = transform.rotation.y * pi / 180.0f + animation_rotation;
	const float rz = transform.rotation.z * pi / 180.0f;
	return multiply(rotationZ(rz), multiply(rotationY(ry), rotationX(rx)));
}

bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Buffer& output) {
	auto& context = graphics::internal::context;
	const VkBufferCreateInfo buffer_info = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = size, .usage = usage, .sharingMode = VK_SHARING_MODE_EXCLUSIVE};
	const VmaAllocationCreateInfo allocation_info = {
		.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT,
		.usage = VMA_MEMORY_USAGE_AUTO};
	VmaAllocationInfo result_info{};
	if (vmaCreateBuffer(context.allocator, &buffer_info, &allocation_info, &output.handle,
						&output.allocation, &result_info) != VK_SUCCESS) return false;
	output.mapped = result_info.pMappedData;
	output.size = size;
	return true;
}

void destroyBuffer(Buffer& buffer) {
	if (buffer.handle != VK_NULL_HANDLE) {
		vmaDestroyBuffer(graphics::internal::context.allocator, buffer.handle, buffer.allocation);
		buffer = {};
	}
}

bool ensureBufferSize(Buffer& buffer, VkDeviceSize required, VkDeviceSize limit,
					  VkBufferUsageFlags usage) {
	if (required <= buffer.size) return true;
	const VkDeviceSize capacity = std::min(limit, std::max(required, buffer.size * 2));
	Buffer replacement;
	if (!createBuffer(capacity, usage, replacement)) return false;
	destroyBuffer(buffer);
	buffer = replacement;
	return true;
}

void writeBuffer(const Buffer& buffer, const void* data, size_t bytes, VkDeviceSize offset = 0) {
	std::memcpy(static_cast<std::byte*>(buffer.mapped) + offset, data, bytes);
	vmaFlushAllocation(graphics::internal::context.allocator, buffer.allocation, offset, bytes);
}

bool createMeshBuffers() {
	std::array<Vertex, floor_first_vertex + 4> vertices{};
	std::array<uint16_t, octahedron_index_count + floor_index_count> indices{};
	for (size_t i = 0; i < 2; ++i) {
		const Vec3 p = octahedron_positions[i];
		vertices[i] = {p, {0.5f, 0.04f}, lab2::normalized(p)};
	}
	// Each face samples a triangle of the texture. Equator positions need two UVs at the seams.
	for (size_t i = 2; i < octahedron_positions.size(); ++i) {
		const Vec3 p = octahedron_positions[i];
		const Vec3 normal = lab2::normalized(p);
		vertices[2 * i - 2] = {p, {0.04f, 0.96f}, normal};
		vertices[2 * i - 1] = {p, {0.96f, 0.96f}, normal};
	}
	for (size_t i = 0; i < octahedron_faces.size(); ++i) {
		const uint16_t position = octahedron_faces[i];
		const bool lower_half = i >= octahedron_index_count / 2;
		// Below the equator, winding reverses the two corners on each shared edge.
		const bool right_uv = (i % 3 == 2) != lower_half;
		indices[i] = position < 2 ? position : static_cast<uint16_t>(2 * position - 2 + right_uv);
	}
	constexpr std::array<Vec3, 4> floor_positions = {{
		{-1, 0, -1}, {-1, 0, 1}, {1, 0, 1}, {1, 0, -1},
	}};
	constexpr std::array<UV, 4> floor_uvs = {{{0, 0}, {0, 4}, {5, 4}, {5, 0}}};
	for (size_t i = 0; i < floor_positions.size(); ++i) {
		vertices[floor_first_vertex + i] = {floor_positions[i], floor_uvs[i], {0, 1, 0}};
	}
	constexpr uint16_t floor_indices[] = {0, 1, 2, 0, 2, 3};
	std::copy(std::begin(floor_indices), std::end(floor_indices), indices.begin() + octahedron_index_count);
	if (!lab3::uploadBuffer(vertices.data(), sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
		vertex_buffer.handle, vertex_buffer.allocation)) {
		std::cerr << "Failed to upload vertex buffer\n";
		return false;
	}
	if (!lab3::uploadBuffer(indices.data(), sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
		index_buffer.handle, index_buffer.allocation)) {
		std::cerr << "Failed to upload index buffer\n";
		return false;
	}
	return true;
}

bool createMaterials() {
	if (!lab3::createSampler(material_sampler) || !lab3::createBlackTexture(black_texture)) return false;
	for (uint32_t i = 0; i < material_count; ++i) {
		const auto& files = material_files[i];
		auto& material = materials[i];
		if (!lab3::createTexture(files.albedo, VK_FORMAT_R8G8B8A8_SRGB, material.albedo) ||
			(files.specular && !lab3::createTexture(files.specular, VK_FORMAT_R8G8B8A8_UNORM, material.specular)) ||
			(files.emissive && !lab3::createTexture(files.emissive, VK_FORMAT_R8G8B8A8_SRGB, material.emissive))) {
			return false;
		}
	}
	return true;
}

bool createSetLayout(const VkDescriptorSetLayoutBinding* bindings, uint32_t count,
					 VkDescriptorSetLayout& layout) {
	const VkDescriptorSetLayoutCreateInfo layout_info = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = count, .pBindings = bindings};
	return vkCreateDescriptorSetLayout(graphics::internal::context.device,
		&layout_info, nullptr, &layout) == VK_SUCCESS;
}

void writeDescriptor(VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
					 const Buffer& buffer, VkDeviceSize range = VK_WHOLE_SIZE) {
	const VkDescriptorBufferInfo info = {.buffer = buffer.handle, .offset = 0,
		.range = range == VK_WHOLE_SIZE ? buffer.size : range};
	const VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = set, .dstBinding = binding, .descriptorCount = 1,
		.descriptorType = type, .pBufferInfo = &info};
	vkUpdateDescriptorSets(graphics::internal::context.device, 1, &write, 0, nullptr);
}

void writeImageDescriptor(VkDescriptorSet set, uint32_t binding, const VkDescriptorImageInfo& info) {
	const VkWriteDescriptorSet write = {
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = binding,
		.descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &info,
	};
	vkUpdateDescriptorSets(graphics::internal::context.device, 1, &write, 0, nullptr);
}

void writeTexture(VkDescriptorSet set, uint32_t binding, const lab3::Texture& texture) {
	writeImageDescriptor(set, binding, {
		.sampler = material_sampler,
		.imageView = texture.view != VK_NULL_HANDLE ? texture.view : black_texture.view,
		.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
	});
}

bool createDescriptors() {
	auto& context = graphics::internal::context;
	const VkDescriptorSetLayoutBinding scene_bindings[] = {
		{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	const VkDescriptorSetLayoutBinding material_bindings[] = {
		{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	if (!createSetLayout(scene_bindings, static_cast<uint32_t>(std::size(scene_bindings)), scene_layout) ||
		!createSetLayout(material_bindings, static_cast<uint32_t>(std::size(material_bindings)), material_layout)) return false;

	const VkDescriptorPoolSize pool_sizes[] = {
		{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1},
		{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
		{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, material_count},
		{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, material_count * 3 + lab4::shadow_map_count},
	};
	const VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = material_count + 1, .poolSizeCount = static_cast<uint32_t>(std::size(pool_sizes)),
		.pPoolSizes = pool_sizes};
	if (vkCreateDescriptorPool(context.device, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) return false;
	std::array<VkDescriptorSetLayout, material_count + 1> layouts{};
	layouts.fill(material_layout);
	layouts[0] = scene_layout;
	std::array<VkDescriptorSet, material_count + 1> sets{};
	const VkDescriptorSetAllocateInfo allocate_info = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
		.descriptorSetCount = material_count + 1, .pSetLayouts = layouts.data()};
	if (vkAllocateDescriptorSets(context.device, &allocate_info, sets.data()) != VK_SUCCESS) return false;
	scene_set = sets[0];
	if (!createBuffer(sizeof(SceneUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, scene_buffer) ||
		!createBuffer(model_stride * object_count, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, model_buffer) ||
		!createBuffer(sizeof(LightHeader) + sizeof(GpuPointLight), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, point_buffer) ||
		!createBuffer(sizeof(LightHeader) + sizeof(GpuSpotLight), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, spot_buffer)) {
		return false;
	}
	writeDescriptor(scene_set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, scene_buffer);
	writeDescriptor(scene_set, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, point_buffer);
	writeDescriptor(scene_set, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, spot_buffer);
	writeImageDescriptor(scene_set, 3, shadow_maps.descriptor(lab4::sun_shadow_index));
	writeImageDescriptor(scene_set, 4, shadow_maps.descriptor(lab4::spot_shadow_index));
	for (uint32_t i = 0; i < material_count; ++i) {
		auto& material = materials[i];
		material.descriptor_set = sets[i + 1];
		writeDescriptor(material.descriptor_set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
			model_buffer, sizeof(ModelUniforms));
		writeTexture(material.descriptor_set, 1, material.albedo);
		writeTexture(material.descriptor_set, 2, material.specular);
		writeTexture(material.descriptor_set, 3, material.emissive);
	}
	return true;
}

VkShaderModule createShaderModule(const char* path) {
	std::ifstream file(path, std::ios::ate | std::ios::binary);
	const auto bytes = static_cast<std::streamoff>(file.tellg());
	if (bytes <= 0 || bytes % sizeof(uint32_t) != 0) {
		std::cerr << "Missing or invalid SPIR-V shader: " << path << '\n';
		return VK_NULL_HANDLE;
	}
	std::vector<uint32_t> code(static_cast<size_t>(bytes) / sizeof(uint32_t));
	file.seekg(0);
	if (!file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(bytes))) {
		std::cerr << "Cannot read SPIR-V shader: " << path << '\n';
		return VK_NULL_HANDLE;
	}
	const VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = static_cast<size_t>(bytes), .pCode = code.data()};
	VkShaderModule module = VK_NULL_HANDLE;
	if (vkCreateShaderModule(graphics::internal::context.device, &info, nullptr, &module) != VK_SUCCESS) {
		std::cerr << "Cannot create shader module: " << path << '\n';
		return VK_NULL_HANDLE;
	}
	return module;
}

bool createShadowMaps() {
	const VkShaderModule shader = createShaderModule("shaders/shadow.vert.spv");
	if (!shader) return false;
	const bool initialized = shadow_maps.initialize(sizeof(Vertex), shader);
	vkDestroyShaderModule(graphics::internal::context.device, shader, nullptr);
	return initialized;
}

bool createGraphicsPipeline(const char* vertex_path, const char* fragment_path, uint32_t stride,
							const VkVertexInputAttributeDescription* attributes, uint32_t attribute_count,
							VkPrimitiveTopology topology, VkCullModeFlags cull_mode, VkPipeline& output) {
	auto& context = graphics::internal::context;
	VkShaderModule vertex_module = createShaderModule(vertex_path);
	VkShaderModule fragment_module = createShaderModule(fragment_path);
	if (vertex_module == VK_NULL_HANDLE || fragment_module == VK_NULL_HANDLE) {
		std::cerr << "Failed to load compiled shaders; build the CMake shader target\n";
		if (vertex_module) vkDestroyShaderModule(context.device, vertex_module, nullptr);
		if (fragment_module) vkDestroyShaderModule(context.device, fragment_module, nullptr);
		return false;
	}
	const VkPipelineShaderStageCreateInfo stages[] = {
		{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		 .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex_module, .pName = "main"},
		{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		 .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment_module, .pName = "main"}};
	const VkVertexInputBindingDescription binding = {
		.binding = 0, .stride = stride, .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
	const VkPipelineVertexInputStateCreateInfo vertex_input = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		.vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
		.vertexAttributeDescriptionCount = attribute_count, .pVertexAttributeDescriptions = attributes};
	const VkPipelineInputAssemblyStateCreateInfo input_assembly = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = topology};
	const VkPipelineViewportStateCreateInfo viewport_state = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1, .scissorCount = 1};
	const VkPipelineRasterizationStateCreateInfo rasterization = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = cull_mode,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f};
	const VkPipelineMultisampleStateCreateInfo multisampling = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	const VkPipelineDepthStencilStateCreateInfo depth_stencil = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
		.depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE,
		.depthCompareOp = VK_COMPARE_OP_LESS};
	const VkPipelineColorBlendAttachmentState color_attachment = {
		.blendEnable = VK_FALSE, .colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
		VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT};
	const VkPipelineColorBlendStateCreateInfo color_blending = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1, .pAttachments = &color_attachment};
	const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	const VkPipelineDynamicStateCreateInfo dynamic_state = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
		.dynamicStateCount = 2, .pDynamicStates = dynamic_states};
	const VkGraphicsPipelineCreateInfo pipeline_info = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.stageCount = 2, .pStages = stages, .pVertexInputState = &vertex_input,
		.pInputAssemblyState = &input_assembly, .pViewportState = &viewport_state,
		.pRasterizationState = &rasterization, .pMultisampleState = &multisampling,
		.pDepthStencilState = &depth_stencil, .pColorBlendState = &color_blending,
		.pDynamicState = &dynamic_state, .layout = pipeline_layout,
		.renderPass = context.render_pass, .subpass = 0};
	const VkResult result = vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1,
		&pipeline_info, nullptr, &output);
	vkDestroyShaderModule(context.device, fragment_module, nullptr);
	vkDestroyShaderModule(context.device, vertex_module, nullptr);
	if (result != VK_SUCCESS) { std::cerr << "Failed to create graphics pipeline\n"; return false; }
	return true;
}

bool createPipelines() {
	const VkDescriptorSetLayout layouts[] = {scene_layout, material_layout};
	const VkPushConstantRange sampling_range = {
		.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT, .offset = 0, .size = sizeof(SamplingConstants),
	};
	const VkPipelineLayoutCreateInfo pipeline_layout_info = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 2, .pSetLayouts = layouts,
		.pushConstantRangeCount = 1, .pPushConstantRanges = &sampling_range};
	if (vkCreatePipelineLayout(graphics::internal::context.device, &pipeline_layout_info,
		nullptr, &pipeline_layout) != VK_SUCCESS) return false;

	const VkVertexInputAttributeDescription model_attributes[] = {
		{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
		{1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
		{2, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
	};
	const VkVertexInputAttributeDescription marker_attributes[] = {
		{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(lab2::MarkerVertex, position)},
		{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(lab2::MarkerVertex, color)},
	};
	constexpr auto marker_vert = "shaders/markers.vert.spv";
	constexpr auto marker_frag = "shaders/markers.frag.spv";
	return createGraphicsPipeline("shaders/lighting.vert.spv", "shaders/lighting.frag.spv",
			sizeof(Vertex), model_attributes, 3, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_BACK_BIT, pipeline)
		&& createGraphicsPipeline(marker_vert, marker_frag, sizeof(lab2::MarkerVertex),
			marker_attributes, 2, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_CULL_MODE_NONE, marker_pipeline)
		&& createGraphicsPipeline(marker_vert, marker_frag, sizeof(lab2::MarkerVertex),
			marker_attributes, 2, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_CULL_MODE_NONE, cone_pipeline);
}

void resetTransforms() {
	objects[0].transform = {{-1.15f, 0.0f, 0.0f}, {20.0f, 25.0f, 0.0f}, {0.9f, 0.9f, 0.9f}};
	objects[1].transform = {{ 1.15f, 0.0f, 0.0f}, {-15.0f, -25.0f, 10.0f}, {0.75f, 0.75f, 0.75f}};
	objects[2].transform = {{0.0f, -1.55f, 0.0f}, {}, {5.0f, 1.0f, 4.0f}};
	for (uint32_t i = 0; i < object_count; ++i) {
		auto& object = objects[i];
		object.material = static_cast<int>(i);
		object.animate_sampling = i == 1;
		object.specular = {0.8f, 0.8f, 0.8f};
		object.shininess = 32.0f;
	}
}

void drawTextureEditor(const char* label, RenderObject& object) {
	ImGui::PushID(label);
	ImGui::Combo(label, &object.material, material_names, static_cast<int>(material_count));
	ImGui::Checkbox("Animated sampling", &object.animate_sampling);
	ImGui::PopID();
}

void drawTransformEditor(const char* label, RenderObject& object) {
	if (!ImGui::TreeNode(label)) return;
	auto edit_transform = [](const char* name, Vec3& value, float low, float high) {
		float xyz[] = {value.x, value.y, value.z};
		if (ImGui::SliderFloat3(name, xyz, low, high, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
			value = {xyz[0], xyz[1], xyz[2]};
		}
	};
	edit_transform("Position", object.transform.position, -6.0f, 6.0f);
	edit_transform("Rotation (degrees)", object.transform.rotation, -180.0f, 180.0f);
	edit_transform("Scale", object.transform.scale, 0.1f, 6.0f);
	ImGui::ColorEdit3("Specular color", object.specular.data());
	ImGui::SliderFloat("Shininess", &object.shininess, 1.0f, 256.0f, "%.0f",
		ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
	ImGui::TreePop();
}

void drawControls() {
	ImGui::SetNextWindowPos({16, 16}, ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize({355, 640}, ImGuiCond_FirstUseEver);
	const bool expanded = ImGui::Begin("Vulkan Lab #4 - Controls");
	if (!expanded) {
		ImGui::End();
		return;
	}
	lab4::drawShadowControls(shadow_settings, scene.spots);
	if (ImGui::CollapsingHeader("Textures")) {
		drawTextureEditor("Octahedron A", objects[0]);
		drawTextureEditor("Octahedron B", objects[1]);
		drawTextureEditor("Floor", objects[2]);
		ImGui::Checkbox("Emissive only (lights off)", &emissive_preview);
	}
	ImGui::Separator();
	ImGui::TextUnformatted("Projection");
	if (ImGui::RadioButton("Perspective", perspective_projection)) perspective_projection = true;
	ImGui::SameLine();
	if (ImGui::RadioButton("Orthographic", !perspective_projection)) perspective_projection = false;
	lab2::drawCameraControls(scene.camera, perspective_projection);
	lab2::drawLightingControls(scene, max_points, max_spots);
	if (ImGui::CollapsingHeader("Models", ImGuiTreeNodeFlags_DefaultOpen)) {
		drawTransformEditor("Octahedron A", objects[0]);
		drawTransformEditor("Octahedron B", objects[1]);
		drawTransformEditor("Floor", objects[2]);
		if (ImGui::Button("Reset models")) resetTransforms();
	}
	if (ImGui::CollapsingHeader("Animation")) {
		if (ImGui::Button(animation_playing ? "Pause" : "Play")) animation_playing = !animation_playing;
		ImGui::SliderFloat("Speed", &animation_speed, 0.0f, 3.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat("Radius", &trajectory_radius, 0.0f, 1.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat("Amplitude", &trajectory_amplitude, 0.0f, 1.25f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		if (ImGui::Button("Reset animation")) animation_time = 0.0f;
	}
	if (buffer_allocation_failed) {
		ImGui::TextWrapped("GPU buffer growth failed. Some lights or markers could not be uploaded.");
	}
	ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
	ImGui::End();
}

Vec4 pack(Vec3 value, float w = 0.0f) {
	return {value.x, value.y, value.z, w};
}

Vec4 pack(const std::array<float, 3>& value, float w) {
	return {value[0], value[1], value[2], w};
}

GpuPointLight toGpu(const lab2::PointLight& light) {
	return {pack(light.position), pack(light.color, light.intensity)};
}

GpuSpotLight toGpu(const lab2::SpotLight& light) {
	return {pack(light.position), pack(light.color, light.intensity),
		pack(lab2::normalized(light.direction)),
		{std::cos(light.inner_angle * lab2::radians_per_degree),
		 std::cos(light.outer_angle * lab2::radians_per_degree), 0.0f, 0.0f}};
}

template<typename Light>
size_t uploadLights(Buffer& buffer, uint32_t binding, const std::vector<Light>& lights, bool enabled) {
	using GpuLight = decltype(toGpu(Light{}));
	const size_t light_count = enabled ? lights.size() : 0;
	const VkDeviceSize required = sizeof(LightHeader) + light_count * sizeof(GpuLight);
	const VkDeviceSize old_size = buffer.size;
	if (!ensureBufferSize(buffer, required, storage_buffer_limit, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
		buffer_allocation_failed = true;
	}
	if (buffer.size != old_size) {
		writeDescriptor(scene_set, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, buffer);
	}
	const auto count = static_cast<uint32_t>(
		std::min<VkDeviceSize>(light_count, (buffer.size - sizeof(LightHeader)) / sizeof(GpuLight)));
	const LightHeader header{count};
	auto* bytes = static_cast<std::byte*>(buffer.mapped);
	std::memcpy(bytes, &header, sizeof(header));
	for (uint32_t i = 0; i < count; ++i) {
		const GpuLight light = toGpu(lights[i]);
		std::memcpy(bytes + sizeof(header) + i * sizeof(light), &light, sizeof(light));
	}
	vmaFlushAllocation(graphics::internal::context.allocator, buffer.allocation, 0,
		sizeof(header) + count * sizeof(GpuLight));
	return count;
}

void updateMarkers(size_t point_count, size_t spot_count) {
	cube_vertices = line_vertices = 0;
	if (!scene.show_markers || point_count + spot_count == 0) return;

	const size_t cubes = (point_count + spot_count) * lab2::cube_vertex_count;
	const size_t lines = spot_count * lab2::cone_vertex_count;
	const VkDeviceSize bytes = (cubes + lines) * sizeof(lab2::MarkerVertex);
	if (!ensureBufferSize(marker_buffer, bytes, std::numeric_limits<VkDeviceSize>::max(),
		VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
		buffer_allocation_failed = true;
		return;
	}
	marker_vertices.clear();
	marker_vertices.reserve(cubes + lines);
	for (size_t i = 0; i < point_count; ++i) {
		const auto& light = scene.points[i];
		lab2::appendCube(marker_vertices, light.position, {light.color[0], light.color[1], light.color[2]});
	}
	for (size_t i = 0; i < spot_count; ++i) {
		const auto& light = scene.spots[i];
		lab2::appendCube(marker_vertices, light.position, {light.color[0], light.color[1], light.color[2]});
	}
	for (size_t i = 0; i < spot_count; ++i) {
		lab2::appendCone(marker_vertices, scene.spots[i]);
	}
	cube_vertices = static_cast<uint32_t>(cubes);
	line_vertices = static_cast<uint32_t>(lines);
	writeBuffer(marker_buffer, marker_vertices.data(), static_cast<size_t>(bytes));
}

Mat4 sunViewProjection(Vec3 direction) {
	constexpr float distance = 18.0f;
	const Vec3 eye{-distance * direction.x, -0.8f - distance * direction.y, -distance * direction.z};
	return multiply(orthographic(shadow_settings.sun_half_extent, 1.0f, 0.1f, 40.0f),
		lab4::lookAt(eye, direction));
}

Mat4 spotViewProjection(const lab2::SpotLight& spot) {
	const float fov = 2.0f * std::max(spot.outer_angle, 0.25f) * lab2::radians_per_degree;
	return multiply(perspective(fov, 1.0f, 0.05f, 80.0f), lab4::lookAt(spot.position, spot.direction));
}

void updateUniforms() {
	const auto& extent = graphics::internal::context.swapchain_extent;
	const float aspect = extent.height == 0 ? 1.0f :
		static_cast<float>(extent.width) / static_cast<float>(extent.height);
	const Mat4 projection = perspective_projection
		? perspective(scene.camera.fov * lab2::radians_per_degree, aspect, 0.1f, 100.0f)
		: orthographic(4.4f, aspect, 0.1f, 100.0f);
	const bool lighting_enabled = !emissive_preview;
	buffer_allocation_failed = false;
	const auto point_count = uploadLights(point_buffer, 1, scene.points, lighting_enabled);
	const auto spot_count = uploadLights(spot_buffer, 2, scene.spots, lighting_enabled);
	updateMarkers(point_count, spot_count);

	const Vec3 sun_direction = lab2::normalized(scene.directional_direction);
	const int spot_index = shadow_settings.spot_enabled && shadow_settings.spot_index >= 0 &&
		static_cast<size_t>(shadow_settings.spot_index) < spot_count ? shadow_settings.spot_index : -1;
	shadow_active[lab4::sun_shadow_index] = shadow_settings.sun_enabled && lighting_enabled;
	shadow_active[lab4::spot_shadow_index] = spot_index >= 0;
	light_matrices[lab4::sun_shadow_index] = sunViewProjection(sun_direction);
	light_matrices[lab4::spot_shadow_index] = spot_index >= 0 ? spotViewProjection(scene.spots[spot_index]) : identity();
	const SceneUniforms scene_uniforms{
		.view_projection = multiply(projection, lab2::viewMatrix(scene.camera)),
		.camera_position = pack(scene.camera.position, perspective_projection ? 0.0f : 1.0f),
		.camera_forward = pack(lab2::cameraForward(scene.camera)),
		.ambient = pack(scene.ambient_color, lighting_enabled ? scene.ambient_intensity : 0.0f),
		.directional_direction = pack(sun_direction),
		.directional_color = pack(scene.directional_color, lighting_enabled ? scene.directional_intensity : 0.0f),
		.sun_view_projection = light_matrices[lab4::sun_shadow_index],
		.spot_view_projection = light_matrices[lab4::spot_shadow_index],
		.shadow_options = {shadow_active[lab4::sun_shadow_index] ? 1 : 0, spot_index, shadow_settings.pcf_radius, 0},
	};
	writeBuffer(scene_buffer, &scene_uniforms, sizeof(scene_uniforms));

	for (uint32_t i = 0; i < object_count; ++i) {
		const auto& object = objects[i];
		const auto& transform = object.transform;
		const float phase = animation_time + static_cast<float>(i) * pi;
		Vec3 position = transform.position;
		float spin = 0.0f;
		if (i < octahedron_count) {
			position.x += trajectory_radius * (std::cos(phase) - (i == 0 ? 1.0f : -1.0f));
			position.y += trajectory_amplitude * std::sin(2.0f * phase);
			position.z += 0.35f * trajectory_radius * std::sin(phase);
			spin = animation_time * 0.35f;
		}
		const Mat4 rotation = objectRotation(transform, spin);
		const Vec3 inverse_scale{1.0f / transform.scale.x, 1.0f / transform.scale.y, 1.0f / transform.scale.z};
		model_matrices[i] = multiply(translation(position), multiply(rotation, scaling(transform.scale)));
		const ModelUniforms uniforms{
			.model = model_matrices[i],
			.normal_matrix = multiply(rotation, scaling(inverse_scale)), // inverse transpose of R * S
			.specular = pack(object.specular, object.shininess),
		};
		writeBuffer(model_buffer, &uniforms, sizeof(uniforms), model_stride * i);
	}
}

void bindSceneMesh(VkCommandBuffer command) {
	const VkDeviceSize vertex_offset = 0;
	vkCmdBindVertexBuffers(command, 0, 1, &vertex_buffer.handle, &vertex_offset);
	vkCmdBindIndexBuffer(command, index_buffer.handle, 0, VK_INDEX_TYPE_UINT16);
}

void renderShadowMaps(VkCommandBuffer command) {
	bindSceneMesh(command);
	for (uint32_t light = 0; light < lab4::shadow_map_count; ++light) {
		shadow_maps.begin(command, light, shadow_settings.constant_bias, shadow_settings.slope_bias);
		if (shadow_active[light]) {
			for (uint32_t i = 0; i < object_count; ++i) {
				const MeshDraw mesh = meshDraw(i);
				const Mat4 mvp = multiply(light_matrices[light], model_matrices[i]);
				shadow_maps.draw(command, mvp.data.data(), mesh.index_count, mesh.first_index, mesh.vertex_offset);
			}
		}
		shadow_maps.end(command, light);
	}
}

} // namespace

bool initialize() {
	static_assert(sizeof(Vertex) == 8 * sizeof(float));
	static_assert(sizeof(lab2::MarkerVertex) == 6 * sizeof(float));
	static_assert(sizeof(SceneUniforms) == 288 && offsetof(SceneUniforms, sun_view_projection) == 144 &&
		offsetof(SceneUniforms, spot_view_projection) == 208 && offsetof(SceneUniforms, shadow_options) == 272);
	static_assert(sizeof(ModelUniforms) == 144 && offsetof(ModelUniforms, specular) == 128);
	static_assert(sizeof(SamplingConstants) == 8 && offsetof(SamplingConstants, flags) == 4);
	static_assert(sizeof(GpuPointLight) == 32 && sizeof(GpuSpotLight) == 64 && sizeof(LightHeader) == 16);

	VkPhysicalDeviceProperties properties{};
	vkGetPhysicalDeviceProperties(graphics::internal::context.physical_device, &properties);
	const VkDeviceSize alignment = properties.limits.minUniformBufferOffsetAlignment;
	model_stride = (sizeof(ModelUniforms) + alignment - 1) & ~(alignment - 1);
	if (model_stride * (object_count - 1) > std::numeric_limits<uint32_t>::max()) {
		std::cerr << "Model uniform offsets exceed Vulkan's dynamic offset range\n";
		return false;
	}
	storage_buffer_limit = properties.limits.maxStorageBufferRange;
	const size_t light_budget = static_cast<size_t>(storage_buffer_limit - sizeof(LightHeader));
	constexpr size_t vertex_budget = std::numeric_limits<uint32_t>::max() / 2;
	max_points = std::min(light_budget / sizeof(GpuPointLight), vertex_budget / lab2::cube_vertex_count);
	max_spots = std::min(light_budget / sizeof(GpuSpotLight),
		vertex_budget / (lab2::cube_vertex_count + lab2::cone_vertex_count));

	resetTransforms();
	const bool uploaded = lab3::initializeUploads() && createMeshBuffers() && createMaterials();
	lab3::shutdownUploads();
	if (!uploaded || !createShadowMaps() || !createDescriptors() || !createPipelines()) {
		shutdown();
		return false;
	}
	return true;
}

void shutdown() {
	auto& context = graphics::internal::context;
	vkQueueWaitIdle(context.graphics_queue);
	if (cone_pipeline != VK_NULL_HANDLE) vkDestroyPipeline(context.device, cone_pipeline, nullptr);
	if (marker_pipeline != VK_NULL_HANDLE) vkDestroyPipeline(context.device, marker_pipeline, nullptr);
	if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(context.device, pipeline, nullptr);
	if (pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(context.device, pipeline_layout, nullptr);
	if (descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(context.device, descriptor_pool, nullptr);
	if (scene_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(context.device, scene_layout, nullptr);
	if (material_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(context.device, material_layout, nullptr);
	shadow_maps.shutdown();
	for (Material& material : materials) {
		lab3::destroyTexture(material.emissive);
		lab3::destroyTexture(material.specular);
		lab3::destroyTexture(material.albedo);
		material.descriptor_set = VK_NULL_HANDLE;
	}
	lab3::destroyTexture(black_texture);
	if (material_sampler != VK_NULL_HANDLE) vkDestroySampler(context.device, material_sampler, nullptr);
	material_sampler = VK_NULL_HANDLE;
	destroyBuffer(model_buffer);
	destroyBuffer(scene_buffer);
	destroyBuffer(point_buffer);
	destroyBuffer(spot_buffer);
	destroyBuffer(marker_buffer);
	destroyBuffer(index_buffer);
	destroyBuffer(vertex_buffer);
	pipeline = VK_NULL_HANDLE; pipeline_layout = VK_NULL_HANDLE;
	marker_pipeline = cone_pipeline = VK_NULL_HANDLE;
	scene_layout = material_layout = VK_NULL_HANDLE;
	descriptor_pool = VK_NULL_HANDLE;
	scene_set = VK_NULL_HANDLE;
}

void update(double time) {
	const float delta_time = previous_time == 0.0 ? 0.0f : static_cast<float>(time - previous_time);
	previous_time = time;
	sampling_time = static_cast<float>(time);
	if (animation_playing) animation_time += delta_time * animation_speed;
	lab2::updateCameraInput(scene.camera, delta_time);
	drawControls();
	updateUniforms();
}

void render(const graphics::internal::FrameData& fd) {
	const VkCommandBufferBeginInfo begin_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
	if (vkResetCommandBuffer(fd.command_buffer, 0) != VK_SUCCESS ||
		vkBeginCommandBuffer(fd.command_buffer, &begin_info) != VK_SUCCESS) {
		std::cerr << "Failed to begin application command buffer\n"; return;
	}
	renderShadowMaps(fd.command_buffer);
	const VkClearColorValue background = emissive_preview
		? VkClearColorValue{{0.002f, 0.003f, 0.006f, 1.0f}}
		: VkClearColorValue{{0.025f, 0.035f, 0.055f, 1.0f}};
	const VkClearValue clear_values[] = {{.color = background}, {.depthStencil = {1.0f, 0}}};
	const VkRenderPassBeginInfo render_pass = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass = graphics::internal::context.render_pass, .framebuffer = fd.framebuffer,
		.renderArea = {.extent = graphics::internal::context.swapchain_extent},
		.clearValueCount = 2, .pClearValues = clear_values};
	vkCmdBeginRenderPass(fd.command_buffer, &render_pass, VK_SUBPASS_CONTENTS_INLINE);
	const VkExtent2D extent = graphics::internal::context.swapchain_extent;
	const VkViewport viewport = {0.0f, 0.0f, static_cast<float>(extent.width),
		static_cast<float>(extent.height), 0.0f, 1.0f};
	const VkRect2D scissor = {.extent = extent};
	vkCmdSetViewport(fd.command_buffer, 0, 1, &viewport);
	vkCmdSetScissor(fd.command_buffer, 0, 1, &scissor);
	vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
		pipeline_layout, 0, 1, &scene_set, 0, nullptr);
	bindSceneMesh(fd.command_buffer);
	for (uint32_t i = 0; i < object_count; ++i) {
		const MeshDraw mesh = meshDraw(i);
		const auto& object = objects[i];
		const auto& material = materials[object.material];
		const auto model_offset = static_cast<uint32_t>(model_stride * i);
		vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
			pipeline_layout, 1, 1, &material.descriptor_set, 1, &model_offset);
		const SamplingConstants sampling{sampling_time, object.animate_sampling ? 1u : 0u};
		vkCmdPushConstants(fd.command_buffer, pipeline_layout, VK_SHADER_STAGE_FRAGMENT_BIT,
			0, sizeof(sampling), &sampling);
		vkCmdDrawIndexed(fd.command_buffer, mesh.index_count, 1, mesh.first_index, mesh.vertex_offset, 0);
	}
	if (cube_vertices != 0) {
		const VkDeviceSize vertex_offset = 0;
		vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, marker_pipeline);
		vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &marker_buffer.handle, &vertex_offset);
		vkCmdDraw(fd.command_buffer, cube_vertices, 1, 0, 0);
	}
	if (line_vertices != 0) {
		vkCmdBindPipeline(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, cone_pipeline);
		vkCmdDraw(fd.command_buffer, line_vertices, 1, cube_vertices, 0);
	}
	vkCmdEndRenderPass(fd.command_buffer);
	if (vkEndCommandBuffer(fd.command_buffer) != VK_SUCCESS)
		std::cerr << "Failed to record application command buffer\n";
}

} // namespace application
