/* Shaders and graphics pipelines (GPU-101 .. GPU-113). */

#include <string.h>

#include "src/gpu/args.h"
#include "src/gpu/vulkan/device.h"
#include "src/gpu/vulkan/pipeline.h"
#include "src/gpu/vulkan/resource.h"
#include "src/gpu/vulkan/spirv.h"

/* The words are copied: the caller's bytes need no alignment. */
static EngineResult build_module(GpuShader *shader, const GpuShaderDesc *desc) {
    GpuDevice *device = shader->device;
    uint32_t *words = engine_alloc(shader->allocator, desc->code_size, sizeof *words);
    if (!words) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    memcpy(words, desc->code, desc->code_size);
    const VkShaderModuleCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = desc->code_size, .pCode = words};
    const VkResult driver = vkCreateShaderModule(device->vk, &info, NULL, &shader->vk);
    engine_free(shader->allocator, words);
    if (driver != VK_SUCCESS) {
        shader->vk = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkCreateShaderModule", driver);
    }
    return ENGINE_RESULT_SUCCESS;
}

EngineResult gpu_shader_create(GpuShader **out, GpuDevice *device, const EngineAllocator *allocator, const GpuShaderDesc *desc) {
    GPU_RESET(out, NULL);
    if (device) {
        gpu_vk_device_flush_messages(device);
    }
    if (!out || !device || !gpu_allocator_is_usable(allocator) || !desc || !desc->code || desc->code_size == 0 ||
        desc->format < GPU_SHADER_FORMAT_SPIRV || desc->format > GPU_SHADER_FORMAT_METALLIB ||
        (desc->stage != GPU_SHADER_STAGE_VERTEX && desc->stage != GPU_SHADER_STAGE_FRAGMENT)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    /* GPU-101: before any byte is read. */
    if (desc->code_size > GPU_SHADER_MAX_SIZE || desc->format != GPU_SHADER_FORMAT_SPIRV) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    GpuVkEntryPoint entry = {0};
    EngineResult result = gpu_vk_spirv_check(desc->code, desc->code_size, desc->stage, &entry);
    if (result != ENGINE_RESULT_SUCCESS) {
        return result;
    }
    if (device->lost) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    GpuShader *shader =
        engine_alloc(allocator, sizeof *shader + entry.name_size, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!shader) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    *shader = (GpuShader){.allocator = allocator, .device = device, .stage = desc->stage};
    /* A literal string fills each word from its low byte up, whatever the
     * host's byte order. */
    for (size_t i = 0; i < entry.name_size; i++) {
        uint32_t word;
        memcpy(&word, desc->code + entry.name + i / 4 * 4, sizeof word);
        shader->entry[i] = (char)(word >> (i % 4 * 8));
    }
    result = build_module(shader, desc);
    gpu_vk_device_flush_messages(device);
    if (result != ENGINE_RESULT_SUCCESS) {
        engine_free(allocator, shader);
        return result;
    }
    device->child_count++;
    *out = shader;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_shader_destroy(GpuShader *shader) {
    if (!shader) {
        return;
    }
    GpuDevice *device = shader->device;
    vkDestroyShaderModule(device->vk, shader->vk, NULL); /* pipelines do not need it (GPU-103) */
    engine_free(shader->allocator, shader);
    device->child_count--;
    gpu_vk_device_flush_messages(device);
}

/* Bytes of a vertex format; 0: unknown. */
static uint32_t format_size(int32_t format) {
    switch (format) {
    case GPU_VERTEX_FORMAT_FLOAT32X2: return 8;
    case GPU_VERTEX_FORMAT_FLOAT32X3: return 12;
    case GPU_VERTEX_FORMAT_FLOAT32X4: return 16;
    default: return 0;
    }
}

static VkFormat vertex_format(int32_t format) {
    switch (format) {
    case GPU_VERTEX_FORMAT_FLOAT32X2: return VK_FORMAT_R32G32_SFLOAT;
    case GPU_VERTEX_FORMAT_FLOAT32X3: return VK_FORMAT_R32G32B32_SFLOAT;
    default: return VK_FORMAT_R32G32B32A32_SFLOAT;
    }
}

/* GPU-110. No bound is computed as a sum of the caller's numbers. */
static bool layout_is_valid(const GpuGraphicsPipelineDesc *desc, uint32_t *out_end) {
    const uint32_t stride = desc->vertex_stride;
    if (!desc->attributes || desc->attribute_count == 0 || desc->attribute_count > GPU_VERTEX_MAX_ATTRIBUTES ||
        stride < 4 || stride > GPU_VERTEX_MAX_STRIDE || stride % 4 != 0) {
        return false;
    }
    uint32_t used = 0, end = 0;
    for (uint32_t i = 0; i < desc->attribute_count; i++) {
        const GpuVertexAttribute *attribute = &desc->attributes[i];
        const uint32_t size = format_size(attribute->format);
        if (size == 0 || attribute->location >= GPU_VERTEX_MAX_ATTRIBUTES || (used & (1u << attribute->location)) ||
            attribute->offset % 4 != 0 || attribute->offset > stride || size > stride - attribute->offset) {
            return false;
        }
        used |= 1u << attribute->location;
        end = attribute->offset + size > end ? attribute->offset + size : end;
    }
    *out_end = end;
    return true;
}

/* Everything the description does not say is the same for every pipeline
 * (GPU-112); viewport and scissor follow the pass (GPU-113). */
static VkResult create_pipeline(VkDevice device, const GpuGraphicsPipelineDesc *desc, VkPipelineLayout layout,
                                VkPipeline *out) {
    const GpuShader *shaders[2] = {desc->vertex_shader, desc->fragment_shader};
    VkPipelineShaderStageCreateInfo stages[2];
    for (int i = 0; i < 2; i++) {
        stages[i] = (VkPipelineShaderStageCreateInfo){
            .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            .stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT,
            .module = shaders[i]->vk,
            .pName = shaders[i]->entry};
    }
    VkVertexInputAttributeDescription attributes[GPU_VERTEX_MAX_ATTRIBUTES];
    for (uint32_t i = 0; i < desc->attribute_count; i++) {
        attributes[i] = (VkVertexInputAttributeDescription){.location = desc->attributes[i].location,
                                                            .format = vertex_format(desc->attributes[i].format),
                                                            .offset = desc->attributes[i].offset};
    }
    const VkVertexInputBindingDescription binding = {0, desc->vertex_stride, VK_VERTEX_INPUT_RATE_VERTEX};
    const VkPipelineVertexInputStateCreateInfo input = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = desc->attribute_count,
        .pVertexAttributeDescriptions = attributes};
    const VkPipelineInputAssemblyStateCreateInfo assembly = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkPipelineViewportStateCreateInfo viewport = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1};
    const VkPipelineRasterizationStateCreateInfo raster = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        /* Judged after the viewport, so its negative height is included. */
        .frontFace = VK_FRONT_FACE_CLOCKWISE,
        .lineWidth = 1.0f};
    const VkPipelineMultisampleStateCreateInfo samples = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    const VkPipelineColorBlendAttachmentState target = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                          VK_COLOR_COMPONENT_A_BIT};
    const VkPipelineColorBlendStateCreateInfo blend = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &target};
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2,
        .pDynamicStates = states};
    const VkFormat format = gpu_vk_format(desc->color_format);
    const VkPipelineRenderingCreateInfo rendering = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                     .colorAttachmentCount = 1,
                                                     .pColorAttachmentFormats = &format};
    const VkGraphicsPipelineCreateInfo info = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                               .pNext = &rendering,
                                               .stageCount = 2,
                                               .pStages = stages,
                                               .pVertexInputState = &input,
                                               .pInputAssemblyState = &assembly,
                                               .pViewportState = &viewport,
                                               .pRasterizationState = &raster,
                                               .pMultisampleState = &samples,
                                               .pColorBlendState = &blend,
                                               .pDynamicState = &dynamic,
                                               .layout = layout};
    return vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, NULL, out);
}

static EngineResult build_pipeline(GpuPipeline *pipeline, const GpuGraphicsPipelineDesc *desc) {
    GpuDevice *device = pipeline->device;
    /* Part 2 has no resources: the layout is empty, and only creation needs it. */
    const VkPipelineLayoutCreateInfo info = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkResult driver = vkCreatePipelineLayout(device->vk, &info, NULL, &layout);
    if (driver != VK_SUCCESS) {
        return gpu_vk_device_fail(device, "vkCreatePipelineLayout", driver);
    }
    driver = create_pipeline(device->vk, desc, layout, &pipeline->vk);
    vkDestroyPipelineLayout(device->vk, layout, NULL);
    if (driver != VK_SUCCESS) {
        pipeline->vk = VK_NULL_HANDLE;
        return gpu_vk_device_fail(device, "vkCreateGraphicsPipelines", driver);
    }
    return ENGINE_RESULT_SUCCESS;
}

static bool shader_fits(const GpuShader *shader, const GpuDevice *device, GpuShaderStage stage) {
    return shader && shader->device == device && shader->stage == (int32_t)stage;
}

EngineResult gpu_graphics_pipeline_create(GpuPipeline **out, GpuDevice *device, const EngineAllocator *allocator, const GpuGraphicsPipelineDesc *desc) {
    GPU_RESET(out, NULL);
    if (device) {
        gpu_vk_device_flush_messages(device);
    }
    uint32_t end = 0;
    if (!out || !device || !gpu_allocator_is_usable(allocator) || !desc || desc->reserved != 0 ||
        !shader_fits(desc->vertex_shader, device, GPU_SHADER_STAGE_VERTEX) ||
        !shader_fits(desc->fragment_shader, device, GPU_SHADER_STAGE_FRAGMENT) || !layout_is_valid(desc, &end) ||
        (desc->color_format != GPU_FORMAT_RGBA8_UNORM && desc->color_format != GPU_FORMAT_BGRA8_UNORM)) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (device->lost) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    GpuPipeline *pipeline = engine_alloc(allocator, sizeof *pipeline, ENGINE_ALLOCATOR_DEFAULT_ALIGNMENT);
    if (!pipeline) {
        return ENGINE_RESULT_OUT_OF_MEMORY;
    }
    *pipeline = (GpuPipeline){.allocator = allocator,
                              .device = device,
                              .color_format = desc->color_format,
                              .stride = desc->vertex_stride,
                              .end = end};
    const EngineResult result = build_pipeline(pipeline, desc);
    gpu_vk_device_flush_messages(device);
    if (result != ENGINE_RESULT_SUCCESS) {
        engine_free(allocator, pipeline);
        return result;
    }
    device->child_count++;
    *out = pipeline;
    return ENGINE_RESULT_SUCCESS;
}

void gpu_pipeline_destroy(GpuPipeline *pipeline) {
    if (!pipeline) {
        return;
    }
    GpuDevice *device = pipeline->device;
    vkDestroyPipeline(device->vk, pipeline->vk, NULL);
    engine_free(pipeline->allocator, pipeline);
    device->child_count--;
    gpu_vk_device_flush_messages(device);
}
