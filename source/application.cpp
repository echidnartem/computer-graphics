#include "application.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include <imgui.h>

#include "lab2_controls.hpp"
#include "lab2_markers.hpp"

namespace application {
namespace {

constexpr float pi = 3.14159265358979323846f;
constexpr uint32_t octahedron_count = 2;
constexpr uint32_t object_count = octahedron_count + 1;

using lab2::Mat4;
using lab2::Vec3;
struct Vertex { Vec3 position; Vec3 color; Vec3 normal; };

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
};

struct alignas(16) ModelUniforms {
	Mat4 model;
	Mat4 normal_matrix;
	Vec4 albedo;
	Vec4 specular;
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
	std::array<float, 3> albedo{};
	std::array<float, 3> specular{0.65f, 0.65f, 0.65f};
	float shininess = 32.0f;
	float vertex_color_weight = 0.35f;
	Buffer uniform_buffer;
	VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
};

constexpr std::array<Vec3, 6> octahedron_positions = {{
	{0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {1, 0, 0}, {0, 0, -1}, {-1, 0, 0},
}};

constexpr uint32_t octahedron_index_count = 24;
constexpr uint32_t floor_index_count = 6;
constexpr std::array<uint16_t, octahedron_index_count + floor_index_count> indices = {{
	0, 2, 3,  0, 3, 4,  0, 4, 5,  0, 5, 2,
	1, 3, 2,  1, 4, 3,  1, 5, 4,  1, 2, 5,
	0, 1, 2,  0, 2, 3, // floor indices are relative to its first vertex
}};

Buffer vertex_buffer;
Buffer index_buffer;
Buffer scene_buffer;
Buffer point_buffer;
Buffer spot_buffer;
Buffer marker_buffer;
std::array<RenderObject, object_count> objects;
VkDescriptorSetLayout scene_layout = VK_NULL_HANDLE;
VkDescriptorSetLayout model_layout = VK_NULL_HANDLE;
VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
VkDescriptorSet scene_set = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
VkPipeline pipeline = VK_NULL_HANDLE;
VkPipeline marker_pipeline = VK_NULL_HANDLE;
VkPipeline cone_pipeline = VK_NULL_HANDLE;

lab2::SceneControls scene;
VkDeviceSize storage_buffer_limit = 0;
size_t max_points = 0;
size_t max_spots = 0;
std::vector<lab2::MarkerVertex> marker_vertices;
uint32_t cube_vertices = 0;
uint32_t line_vertices = 0;
bool buffer_allocation_failed = false;

bool perspective_projection = true;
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

std::vector<char> readBinaryFile(const std::string& path) {
	std::ifstream file(path, std::ios::ate | std::ios::binary);
	if (!file) return {};
	const std::streamsize size = file.tellg();
	std::vector<char> data(static_cast<size_t>(size));
	file.seekg(0); file.read(data.data(), size);
	return data;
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

void writeBuffer(const Buffer& buffer, const void* data, size_t bytes) {
	std::memcpy(buffer.mapped, data, bytes);
	vmaFlushAllocation(graphics::internal::context.allocator, buffer.allocation, 0, bytes);
}

bool createMeshBuffers() {
	std::array<Vertex, octahedron_positions.size() + 4> vertices{};
	for (size_t i = 0; i < octahedron_positions.size(); ++i) {
		const Vec3 p = octahedron_positions[i];
		// On the regular octahedron, the averaged adjacent face normals point radially.
		vertices[i] = {p, {p.x * 0.5f + 0.5f, p.y * 0.5f + 0.5f, p.z * 0.5f + 0.5f},
			lab2::normalized(p)};
	}
	constexpr std::array<Vec3, 4> floor_positions = {{
		{-1, 0, -1}, {-1, 0, 1}, {1, 0, 1}, {1, 0, -1},
	}};
	for (size_t i = 0; i < floor_positions.size(); ++i) {
		vertices[octahedron_positions.size() + i] = {floor_positions[i], {1, 1, 1}, {0, 1, 0}};
	}
	if (!createBuffer(sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertex_buffer)) {
		std::cerr << "Failed to create vertex buffer\n"; return false;
	}
	writeBuffer(vertex_buffer, vertices.data(), sizeof(vertices));
	if (!createBuffer(sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, index_buffer)) {
		std::cerr << "Failed to create index buffer\n"; return false;
	}
	writeBuffer(index_buffer, indices.data(), sizeof(indices));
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

void writeDescriptor(VkDescriptorSet set, uint32_t binding, VkDescriptorType type, const Buffer& buffer) {
	const VkDescriptorBufferInfo info = {.buffer = buffer.handle, .offset = 0, .range = buffer.size};
	const VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.dstSet = set, .dstBinding = binding, .descriptorCount = 1,
		.descriptorType = type, .pBufferInfo = &info};
	vkUpdateDescriptorSets(graphics::internal::context.device, 1, &write, 0, nullptr);
}

bool createDescriptors() {
	auto& context = graphics::internal::context;
	const VkDescriptorSetLayoutBinding scene_bindings[] = {
		{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	};
	if (!createSetLayout(scene_bindings, 3, scene_layout) ||
		!createSetLayout(scene_bindings, 1, model_layout)) return false;

	const VkDescriptorPoolSize pool_sizes[] = {
		{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, object_count + 1},
		{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2},
	};
	const VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = object_count + 1, .poolSizeCount = 2, .pPoolSizes = pool_sizes};
	if (vkCreateDescriptorPool(context.device, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) return false;
	std::array<VkDescriptorSetLayout, object_count + 1> layouts{};
	layouts.fill(model_layout);
	layouts[0] = scene_layout;
	std::array<VkDescriptorSet, object_count + 1> sets{};
	const VkDescriptorSetAllocateInfo allocate_info = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
		.descriptorSetCount = object_count + 1, .pSetLayouts = layouts.data()};
	if (vkAllocateDescriptorSets(context.device, &allocate_info, sets.data()) != VK_SUCCESS) return false;
	scene_set = sets[0];
	if (!createBuffer(sizeof(SceneUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, scene_buffer) ||
		!createBuffer(sizeof(LightHeader) + sizeof(GpuPointLight), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, point_buffer) ||
		!createBuffer(sizeof(LightHeader) + sizeof(GpuSpotLight), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, spot_buffer)) {
		return false;
	}
	writeDescriptor(scene_set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, scene_buffer);
	writeDescriptor(scene_set, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, point_buffer);
	writeDescriptor(scene_set, 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, spot_buffer);
	for (uint32_t i = 0; i < object_count; ++i) {
		auto& object = objects[i];
		if (!createBuffer(sizeof(ModelUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
						  object.uniform_buffer)) return false;
		object.descriptor_set = sets[i + 1];
		writeDescriptor(object.descriptor_set, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, object.uniform_buffer);
	}
	return true;
}

VkShaderModule createShaderModule(const std::vector<char>& code) {
	if (code.empty() || code.size() % sizeof(uint32_t) != 0) return VK_NULL_HANDLE;
	const VkShaderModuleCreateInfo info = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = code.size(), .pCode = reinterpret_cast<const uint32_t*>(code.data())};
	VkShaderModule module = VK_NULL_HANDLE;
	if (vkCreateShaderModule(graphics::internal::context.device, &info, nullptr, &module) != VK_SUCCESS)
		return VK_NULL_HANDLE;
	return module;
}

bool createGraphicsPipeline(const char* vertex_path, const char* fragment_path, uint32_t stride,
							const VkVertexInputAttributeDescription* attributes, uint32_t attribute_count,
							VkPrimitiveTopology topology, VkCullModeFlags cull_mode, VkPipeline& output) {
	auto& context = graphics::internal::context;
	VkShaderModule vertex_module = createShaderModule(readBinaryFile(vertex_path));
	VkShaderModule fragment_module = createShaderModule(readBinaryFile(fragment_path));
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
	const VkDescriptorSetLayout layouts[] = {scene_layout, model_layout};
	const VkPipelineLayoutCreateInfo pipeline_layout_info = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 2, .pSetLayouts = layouts};
	if (vkCreatePipelineLayout(graphics::internal::context.device, &pipeline_layout_info,
		nullptr, &pipeline_layout) != VK_SUCCESS) return false;

	const VkVertexInputAttributeDescription model_attributes[] = {
		{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
		{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, color)},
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
	objects[0].albedo = {0.96f, 0.70f, 0.50f};
	objects[1].albedo = {0.57f, 0.78f, 1.0f};
	objects[2].albedo = {0.26f, 0.29f, 0.33f};
	for (RenderObject& object : objects) {
		object.specular = {0.65f, 0.65f, 0.65f};
		object.shininess = 32.0f;
		object.vertex_color_weight = 0.35f;
	}
	objects[2].specular = {0.09f, 0.09f, 0.09f};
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
	ImGui::ColorEdit3("Albedo", object.albedo.data());
	ImGui::ColorEdit3("Specular color", object.specular.data());
	ImGui::SliderFloat("Shininess", &object.shininess, 1.0f, 256.0f, "%.0f",
		ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
	ImGui::SliderFloat("Vertex color mix", &object.vertex_color_weight, 0.0f, 1.0f, "%.2f",
		ImGuiSliderFlags_AlwaysClamp);
	ImGui::TreePop();
}

void drawControls() {
	ImGui::SetNextWindowPos({16, 16}, ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowSize({360, 580}, ImGuiCond_FirstUseEver);
	const bool expanded = ImGui::Begin("Vulkan Lab #2 - Controls");
	if (!expanded) {
		ImGui::End();
		return;
	}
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
size_t uploadLights(Buffer& buffer, uint32_t binding, const std::vector<Light>& lights) {
	using GpuLight = decltype(toGpu(Light{}));
	const VkDeviceSize required = sizeof(LightHeader) + lights.size() * sizeof(GpuLight);
	const VkDeviceSize old_size = buffer.size;
	if (!ensureBufferSize(buffer, required, storage_buffer_limit, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) {
		buffer_allocation_failed = true;
	}
	if (buffer.size != old_size) {
		writeDescriptor(scene_set, binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, buffer);
	}
	const auto count = static_cast<uint32_t>(
		std::min<VkDeviceSize>(lights.size(), (buffer.size - sizeof(LightHeader)) / sizeof(GpuLight)));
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

void updateUniforms() {
	const auto& extent = graphics::internal::context.swapchain_extent;
	const float aspect = extent.height == 0 ? 1.0f :
		static_cast<float>(extent.width) / static_cast<float>(extent.height);
	const Mat4 projection = perspective_projection
		? perspective(scene.camera.fov * lab2::radians_per_degree, aspect, 0.1f, 100.0f)
		: orthographic(4.4f, aspect, 0.1f, 100.0f);
	const SceneUniforms scene_uniforms{
		.view_projection = multiply(projection, lab2::viewMatrix(scene.camera)),
		.camera_position = pack(scene.camera.position, perspective_projection ? 0.0f : 1.0f),
		.camera_forward = pack(lab2::cameraForward(scene.camera)),
		.ambient = pack(scene.ambient_color, scene.ambient_intensity),
		.directional_direction = pack(lab2::normalized(scene.directional_direction)),
		.directional_color = pack(scene.directional_color, scene.directional_intensity),
	};
	writeBuffer(scene_buffer, &scene_uniforms, sizeof(scene_uniforms));

	buffer_allocation_failed = false;
	const auto point_count = uploadLights(point_buffer, 1, scene.points);
	const auto spot_count = uploadLights(spot_buffer, 2, scene.spots);
	updateMarkers(point_count, spot_count);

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
		const ModelUniforms uniforms{
			.model = multiply(translation(position), multiply(rotation, scaling(transform.scale))),
			.normal_matrix = multiply(rotation, scaling(inverse_scale)), // inverse transpose of R * S
			.albedo = pack(object.albedo, object.vertex_color_weight),
			.specular = pack(object.specular, object.shininess),
		};
		writeBuffer(object.uniform_buffer, &uniforms, sizeof(uniforms));
	}
}

} // namespace

bool initialize() {
	static_assert(sizeof(Vertex) == 9 * sizeof(float));
	static_assert(sizeof(lab2::MarkerVertex) == 6 * sizeof(float));
	static_assert(sizeof(SceneUniforms) == 144 && offsetof(SceneUniforms, ambient) == 96);
	static_assert(sizeof(ModelUniforms) == 160 && offsetof(ModelUniforms, specular) == 144);
	static_assert(sizeof(GpuPointLight) == 32 && sizeof(GpuSpotLight) == 64 && sizeof(LightHeader) == 16);

	VkPhysicalDeviceProperties properties{};
	vkGetPhysicalDeviceProperties(graphics::internal::context.physical_device, &properties);
	storage_buffer_limit = properties.limits.maxStorageBufferRange;
	const size_t light_budget = static_cast<size_t>(storage_buffer_limit - sizeof(LightHeader));
	constexpr size_t vertex_budget = std::numeric_limits<uint32_t>::max() / 2;
	max_points = std::min(light_budget / sizeof(GpuPointLight), vertex_budget / lab2::cube_vertex_count);
	max_spots = std::min(light_budget / sizeof(GpuSpotLight),
		vertex_budget / (lab2::cube_vertex_count + lab2::cone_vertex_count));

	resetTransforms();
	if (!createMeshBuffers() || !createDescriptors() || !createPipelines()) {
		shutdown(); return false;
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
	if (model_layout != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(context.device, model_layout, nullptr);
	for (RenderObject& object : objects) destroyBuffer(object.uniform_buffer);
	destroyBuffer(scene_buffer);
	destroyBuffer(point_buffer);
	destroyBuffer(spot_buffer);
	destroyBuffer(marker_buffer);
	destroyBuffer(index_buffer);
	destroyBuffer(vertex_buffer);
	pipeline = VK_NULL_HANDLE; pipeline_layout = VK_NULL_HANDLE;
	marker_pipeline = cone_pipeline = VK_NULL_HANDLE;
	scene_layout = model_layout = VK_NULL_HANDLE;
	descriptor_pool = VK_NULL_HANDLE;
	scene_set = VK_NULL_HANDLE;
}

void update(double time) {
	const float delta_time = previous_time == 0.0 ? 0.0f : static_cast<float>(time - previous_time);
	previous_time = time;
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
	const VkClearValue clear_values[] = {
		{.color = {{0.025f, 0.035f, 0.055f, 1.0f}}}, {.depthStencil = {1.0f, 0}}};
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
	const VkDeviceSize vertex_offset = 0;
	vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &vertex_buffer.handle, &vertex_offset);
	vkCmdBindIndexBuffer(fd.command_buffer, index_buffer.handle, 0, VK_INDEX_TYPE_UINT16);
	for (uint32_t i = 0; i < object_count; ++i) {
		const bool is_floor = i == octahedron_count;
		vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
			pipeline_layout, 1, 1, &objects[i].descriptor_set, 0, nullptr);
		vkCmdDrawIndexed(fd.command_buffer, is_floor ? floor_index_count : octahedron_index_count,
			1, is_floor ? octahedron_index_count : 0,
			is_floor ? static_cast<int32_t>(octahedron_positions.size()) : 0, 0);
	}
	if (cube_vertices != 0) {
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
