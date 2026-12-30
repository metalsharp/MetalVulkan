/* GPU test: a pipeline with a geometry shader whose vertex shader reads fewer components than its attributes have, one
 * of a float2, one of a uint4 and two of a float4. MoltenVK loads such a pipeline's attributes itself. */
#include "vkcommon.h"
#include <stddef.h>

struct vertex { float pos[2]; float one[2]; uint32_t whole[4]; float two[4]; };

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    static const char *const names[3] = { "gsinput_vert.spv", "gsinput_geom.spv", "gsinput_frag.spv" };
    static const VkShaderStageFlagBits bits[3] = { VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_GEOMETRY_BIT, VK_SHADER_STAGE_FRAGMENT_BIT };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    v13.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    f2.features.geometryShader = VK_TRUE;
    struct vkctx c;
    vkctx_init(&c, &f2, NULL, 0);
    VkPipelineShaderStageCreateInfo stages[3];
    for (int i = 0; i < 3; i++)
    {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        stages[i] = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, bits[i], vkctx_shader(&c, path), "main", NULL };
    }
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkVertexInputBindingDescription vb = { 0, sizeof(struct vertex), VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[4] = {
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(struct vertex, pos) }, { 1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(struct vertex, one) },
        { 2, 0, VK_FORMAT_R32G32B32A32_UINT, offsetof(struct vertex, whole) }, { 3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(struct vertex, two) },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 1, &vb, 4, va };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState ba = { 0 };
    ba.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &ba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &format };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 3, stages, &vi, &ia, NULL, &vp, &rs, &ms, NULL,
                                         &blend, &dy, pl };
    VkPipeline pipe = VK_NULL_HANDLE;
    EXPECT_EQ("vkCreateGraphicsPipelines", vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe), VK_SUCCESS);
    if (!pipe) { printf("FAIL (%d failures)\n", failures); return 1; }

    struct vkbuf buffer = vkctx_buffer(&c, 3 * sizeof(struct vertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    static const float pos[3][2] = { { -1, -1 }, { 3, -1 }, { -1, 3 } };
    for (int i = 0; i < 3; i++)
        ((struct vertex *)buffer.map)[i] = (struct vertex){ { pos[i][0], pos[i][1] }, { 1.0f, 0.25f }, { 128, 1, 2, 3 }, { 0.0f, 1.0f, 0.5f, 0.5f } };
    struct vkimg img = vkctx_image(&c, format, 8, 8, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    VkCommandBuffer cb = vkctx_begin(&c);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vkctx_begin_rendering(cb, &img);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &buffer.buffer, &zero);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
    vkctx_submit(&c, cb);
    for (int i = 0; i < 64; i++) EXPECT_EQ("pixel", ((uint32_t *)rb.map)[i], 0xff0080ffu);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
