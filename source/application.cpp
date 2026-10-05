#include "application.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <imgui.h>

namespace application {
namespace {

constexpr float pi = 3.14159265358979323846f;
constexpr uint32_t object_count = 2;

struct Vec3 { float x; float y; float z; };
struct Mat4 { std::array<float, 16> data{}; };
struct Vertex { Vec3 position; Vec3 color; };

struct Transform {
	Vec3 position{};
	Vec3 rotation{}; // Degrees are convenient for the UI.
	Vec3 scale{1.0f, 1.0f, 1.0f};
};

struct alignas(16) ObjectUniforms {
	Mat4 mvp;
	alignas(16) std::array<float, 4> object_color;
};

struct Buffer {
	VkBuffer handle = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
	void* mapped = nullptr;
};

struct RenderObject {
	Transform transform;
	std::array<float, 3> color;
	Buffer uniform_buffer;
	VkDescriptorSet descriptor_set = VK_NULL_HANDLE;
};

// A regular octahedron: six geometric vertices shared by eight indexed triangles.
// Procedural color maps each local coordinate component from [-1, 1] to [0, 1].
constexpr std::array<Vertex, 6> vertices = {{
	{{ 0.0f,  1.0f,  0.0f}, {0.5f, 1.0f, 0.5f}}, // top
	{{ 0.0f, -1.0f,  0.0f}, {0.5f, 0.0f, 0.5f}}, // bottom
	{{ 0.0f,  0.0f,  1.0f}, {0.5f, 0.5f, 1.0f}}, // front
	{{ 1.0f,  0.0f,  0.0f}, {1.0f, 0.5f, 0.5f}}, // right
	{{ 0.0f,  0.0f, -1.0f}, {0.5f, 0.5f, 0.0f}}, // back
	{{-1.0f,  0.0f,  0.0f}, {0.0f, 0.5f, 0.5f}}, // left
}};

// Counter-clockwise winding when every face is viewed from outside.
constexpr std::array<uint16_t, 24> indices = {{
	0, 2, 3,  0, 3, 4,  0, 4, 5,  0, 5, 2,
	1, 3, 2,  1, 4, 3,  1, 5, 4,  1, 2, 5,
}};

Buffer vertex_buffer;
Buffer index_buffer;
std::array<RenderObject, object_count> objects;
VkDescriptorSetLayout descriptor_set_layout = VK_NULL_HANDLE;
VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
VkPipeline pipeline = VK_NULL_HANDLE;

bool perspective_projection = true;
bool animation_playing = true;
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

Mat4 modelMatrix(const Transform& transform, const Vec3& animation_offset, float animation_rotation) {
	const Vec3 position = {transform.position.x + animation_offset.x,
		transform.position.y + animation_offset.y, transform.position.z + animation_offset.z};
	const float rx = transform.rotation.x * pi / 180.0f;
	const float ry = transform.rotation.y * pi / 180.0f + animation_rotation;
	const float rz = transform.rotation.z * pi / 180.0f;
	const Mat4 rotation = multiply(rotationZ(rz), multiply(rotationY(ry), rotationX(rx)));
	return multiply(translation(position), multiply(rotation, scaling(transform.scale))); // T * R * S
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
	return true;
}

bool createMeshBuffers() {
	if (!createBuffer(sizeof(vertices), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertex_buffer)) {
		std::cerr << "Failed to create vertex buffer\n"; return false;
	}
	std::memcpy(vertex_buffer.mapped, vertices.data(), sizeof(vertices));
	vmaFlushAllocation(graphics::internal::context.allocator, vertex_buffer.allocation, 0, VK_WHOLE_SIZE);
	if (!createBuffer(sizeof(indices), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, index_buffer)) {
		std::cerr << "Failed to create index buffer\n"; return false;
	}
	std::memcpy(index_buffer.mapped, indices.data(), sizeof(indices));
	vmaFlushAllocation(graphics::internal::context.allocator, index_buffer.allocation, 0, VK_WHOLE_SIZE);
	return true;
}

bool createDescriptors() {
	auto& context = graphics::internal::context;
	const VkDescriptorSetLayoutBinding uniform_binding = {.binding = 0,
		.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = 1,
		.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT};
	const VkDescriptorSetLayoutCreateInfo layout_info = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.bindingCount = 1, .pBindings = &uniform_binding};
	if (vkCreateDescriptorSetLayout(context.device, &layout_info, nullptr,
									&descriptor_set_layout) != VK_SUCCESS) return false;
	const VkDescriptorPoolSize pool_size = {
		.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .descriptorCount = object_count};
	const VkDescriptorPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.maxSets = object_count, .poolSizeCount = 1, .pPoolSizes = &pool_size};
	if (vkCreateDescriptorPool(context.device, &pool_info, nullptr, &descriptor_pool) != VK_SUCCESS) return false;
	std::array<VkDescriptorSetLayout, object_count> layouts{}; layouts.fill(descriptor_set_layout);
	std::array<VkDescriptorSet, object_count> sets{};
	const VkDescriptorSetAllocateInfo allocate_info = {
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = descriptor_pool,
		.descriptorSetCount = object_count, .pSetLayouts = layouts.data()};
	if (vkAllocateDescriptorSets(context.device, &allocate_info, sets.data()) != VK_SUCCESS) return false;
	for (uint32_t i = 0; i < object_count; ++i) {
		if (!createBuffer(sizeof(ObjectUniforms), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
						  objects[i].uniform_buffer)) return false;
		objects[i].descriptor_set = sets[i];
		const VkDescriptorBufferInfo buffer_info = {.buffer = objects[i].uniform_buffer.handle,
			.offset = 0, .range = sizeof(ObjectUniforms)};
		const VkWriteDescriptorSet write = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
			.dstSet = objects[i].descriptor_set, .dstBinding = 0, .descriptorCount = 1,
			.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, .pBufferInfo = &buffer_info};
		vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);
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

bool createPipeline() {
	auto& context = graphics::internal::context;
	VkShaderModule vertex_module = createShaderModule(readBinaryFile("shaders/lab.vert.spv"));
	VkShaderModule fragment_module = createShaderModule(readBinaryFile("shaders/lab.frag.spv"));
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
		.binding = 0, .stride = sizeof(Vertex), .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
	const VkVertexInputAttributeDescription attributes[] = {
		{.location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
		 .offset = static_cast<uint32_t>(offsetof(Vertex, position))},
		{.location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT,
		 .offset = static_cast<uint32_t>(offsetof(Vertex, color))}};
	const VkPipelineVertexInputStateCreateInfo vertex_input = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		.vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
		.vertexAttributeDescriptionCount = 2, .pVertexAttributeDescriptions = attributes};
	const VkPipelineInputAssemblyStateCreateInfo input_assembly = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
	const VkPipelineViewportStateCreateInfo viewport_state = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1, .scissorCount = 1};
	const VkPipelineRasterizationStateCreateInfo rasterization = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_BACK_BIT,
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
	const VkPipelineLayoutCreateInfo pipeline_layout_info = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.setLayoutCount = 1, .pSetLayouts = &descriptor_set_layout};
	if (vkCreatePipelineLayout(context.device, &pipeline_layout_info, nullptr,
						   &pipeline_layout) != VK_SUCCESS) return false;
	const VkGraphicsPipelineCreateInfo pipeline_info = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.stageCount = 2, .pStages = stages, .pVertexInputState = &vertex_input,
		.pInputAssemblyState = &input_assembly, .pViewportState = &viewport_state,
		.pRasterizationState = &rasterization, .pMultisampleState = &multisampling,
		.pDepthStencilState = &depth_stencil, .pColorBlendState = &color_blending,
		.pDynamicState = &dynamic_state, .layout = pipeline_layout,
		.renderPass = context.render_pass, .subpass = 0};
	const VkResult result = vkCreateGraphicsPipelines(context.device, VK_NULL_HANDLE, 1,
		&pipeline_info, nullptr, &pipeline);
	vkDestroyShaderModule(context.device, fragment_module, nullptr);
	vkDestroyShaderModule(context.device, vertex_module, nullptr);
	if (result != VK_SUCCESS) { std::cerr << "Failed to create graphics pipeline\n"; return false; }
	return true;
}

void destroyBuffer(Buffer& buffer) {
	if (buffer.handle != VK_NULL_HANDLE) {
		vmaDestroyBuffer(graphics::internal::context.allocator, buffer.handle, buffer.allocation);
		buffer = {};
	}
}

void resetTransforms() {
	objects[0].transform = {{-1.15f, 0.0f, 0.0f}, {20.0f, 25.0f, 0.0f}, {0.9f, 0.9f, 0.9f}};
	objects[1].transform = {{ 1.15f, 0.0f, 0.0f}, {-15.0f, -25.0f, 10.0f}, {0.75f, 0.75f, 0.75f}};
	objects[0].color = {1.0f, 0.72f, 0.45f};
	objects[1].color = {0.55f, 0.8f, 1.0f};
}

void drawTransformEditor(const char* label, RenderObject& object) {
	if (!ImGui::TreeNode(label)) return;
	ImGui::SliderFloat3("Position", &object.transform.position.x, -4.0f, 4.0f);
	ImGui::SliderFloat3("Rotation (degrees)", &object.transform.rotation.x, -180.0f, 180.0f);
	ImGui::SliderFloat3("Scale", &object.transform.scale.x, 0.1f, 3.0f);
	ImGui::ColorEdit3("Object color", object.color.data());
	ImGui::TreePop();
}

void drawControls() {
	ImGui::Begin("Vulkan Lab #1 - Controls");
	ImGui::TextUnformatted("Projection");
	if (ImGui::RadioButton("Perspective", perspective_projection)) perspective_projection = true;
	ImGui::SameLine();
	if (ImGui::RadioButton("Orthographic", !perspective_projection)) perspective_projection = false;
	ImGui::Separator(); ImGui::TextUnformatted("Independent object transforms");
	drawTransformEditor("Object A", objects[0]); drawTransformEditor("Object B", objects[1]);
	if (ImGui::Button("Reset transforms and colors")) resetTransforms();
	ImGui::Separator(); ImGui::TextUnformatted("Animation: orbit + vertical oscillation");
	if (ImGui::Button(animation_playing ? "Pause" : "Play")) animation_playing = !animation_playing;
	ImGui::SliderFloat("Speed", &animation_speed, 0.0f, 3.0f, "%.2f");
	ImGui::SliderFloat("Radius", &trajectory_radius, 0.0f, 1.5f, "%.2f");
	ImGui::SliderFloat("Amplitude", &trajectory_amplitude, 0.0f, 1.25f, "%.2f");
	if (ImGui::Button("Reset animation")) animation_time = 0.0f;
	ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate); ImGui::End();
}

void updateUniforms() {
	const auto& extent = graphics::internal::context.swapchain_extent;
	const float aspect = extent.height == 0 ? 1.0f :
		static_cast<float>(extent.width) / static_cast<float>(extent.height);
	const Mat4 projection = perspective_projection
		? perspective(60.0f * pi / 180.0f, aspect, 0.1f, 100.0f)
		: orthographic(3.2f, aspect, 0.1f, 100.0f);
	const Mat4 view = translation({0.0f, 0.0f, -6.0f});
	for (uint32_t i = 0; i < object_count; ++i) {
		const float phase = animation_time + static_cast<float>(i) * pi;
		const Vec3 offset = {trajectory_radius * std::cos(phase),
			trajectory_amplitude * std::sin(2.0f * phase),
			0.35f * trajectory_radius * std::sin(phase)};
		const Mat4 model = modelMatrix(objects[i].transform, offset, phase * 0.35f);
		const ObjectUniforms uniforms = {.mvp = multiply(projection, multiply(view, model)),
			.object_color = {objects[i].color[0], objects[i].color[1], objects[i].color[2], 1.0f}};
		std::memcpy(objects[i].uniform_buffer.mapped, &uniforms, sizeof(uniforms));
		vmaFlushAllocation(graphics::internal::context.allocator,
			objects[i].uniform_buffer.allocation, 0, sizeof(uniforms));
	}
}

} // namespace

bool initialize() {
	static_assert(sizeof(Vertex) == 6 * sizeof(float));
	static_assert(sizeof(ObjectUniforms) % 16 == 0);
	resetTransforms();
	if (!createMeshBuffers() || !createDescriptors() || !createPipeline()) {
		shutdown(); return false;
	}
	return true;
}

void shutdown() {
	auto& context = graphics::internal::context;
	vkQueueWaitIdle(context.graphics_queue);
	if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(context.device, pipeline, nullptr);
	if (pipeline_layout != VK_NULL_HANDLE) vkDestroyPipelineLayout(context.device, pipeline_layout, nullptr);
	for (RenderObject& object : objects) destroyBuffer(object.uniform_buffer);
	if (descriptor_pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(context.device, descriptor_pool, nullptr);
	if (descriptor_set_layout != VK_NULL_HANDLE)
		vkDestroyDescriptorSetLayout(context.device, descriptor_set_layout, nullptr);
	destroyBuffer(index_buffer); destroyBuffer(vertex_buffer);
	pipeline = VK_NULL_HANDLE; pipeline_layout = VK_NULL_HANDLE;
	descriptor_pool = VK_NULL_HANDLE; descriptor_set_layout = VK_NULL_HANDLE;
}

void update(double time) {
	const float delta_time = previous_time == 0.0 ? 0.0f : static_cast<float>(time - previous_time);
	previous_time = time;
	if (animation_playing) animation_time += delta_time * animation_speed;
	drawControls(); updateUniforms();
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
	const VkDeviceSize vertex_offset = 0;
	vkCmdBindVertexBuffers(fd.command_buffer, 0, 1, &vertex_buffer.handle, &vertex_offset);
	vkCmdBindIndexBuffer(fd.command_buffer, index_buffer.handle, 0, VK_INDEX_TYPE_UINT16);
	for (const RenderObject& object : objects) {
		vkCmdBindDescriptorSets(fd.command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
			pipeline_layout, 0, 1, &object.descriptor_set, 0, nullptr);
		vkCmdDrawIndexed(fd.command_buffer, static_cast<uint32_t>(indices.size()), 1, 0, 0, 0);
	}
	vkCmdEndRenderPass(fd.command_buffer);
	if (vkEndCommandBuffer(fd.command_buffer) != VK_SUCCESS)
		std::cerr << "Failed to record application command buffer\n";
}

} // namespace application
