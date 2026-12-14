/* GPU test: VK_EXT_vertex_input_dynamic_state. One pipeline draws with vertex data laid out four ways, with the layout
 * set before and after the pipeline is bound: interleaved, in a buffer each with another format, a tint per instance
 * with a divisor, and no attribute for the tint. The shader modules and the pipeline layout are destroyed first, and
 * the structures the pipeline was made from overwritten, as an app may. A second round draws with the same layouts. */
#include "vkcommon.h"

#define W 4
#define H 4
#define DRAWS 4

static VkVertexInputBindingDescription2EXT binding(uint32_t b, uint32_t stride, VkVertexInputRate rate, uint32_t divisor)
{
    return (VkVertexInputBindingDescription2EXT){ VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT, NULL, b, stride, rate, divisor };
}
static VkVertexInputAttributeDescription2EXT attribute(uint32_t location, uint32_t b, VkFormat format, uint32_t offset)
{
    return (VkVertexInputAttributeDescription2EXT){ VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT, NULL, location, b, format, offset };
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    struct vkctx c;
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT };
    VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &vf };
    const char *ext[] = { VK_EXT_VERTEX_INPUT_DYNAMIC_STATE_EXTENSION_NAME };
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT enable = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT, NULL, VK_TRUE };
    VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT divisor = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT, &enable, VK_TRUE };
    vkctx_init(&c, &divisor, ext, 1);
    vkGetPhysicalDeviceFeatures2(c.physical, &query);
    EXPECT_EQ("vertexInputDynamicState", vf.vertexInputDynamicState, 1);
    PFN_vkCmdSetVertexInputEXT setVertexInput = (PFN_vkCmdSetVertexInputEXT)vkGetDeviceProcAddr(c.device, "vkCmdSetVertexInputEXT");
    if (!setVertexInput) { printf("FAIL: no vkCmdSetVertexInputEXT\n"); return 1; }

    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    snprintf(path, sizeof(path), "%s/dynvertex_vert.spv", dir);
    VkShaderModule vs = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/dynvertex_frag.spv", dir);
    VkShaderModule fs = vkctx_shader(&c, path);

    char entry[2][8] = { "main", "main" };
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, entry[0], NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, entry[1], NULL },
    };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState ba = { 0 };
    ba.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &ba };
    VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VERTEX_INPUT_EXT, VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 3, dyn };
    VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM, attachment = rgba;
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &attachment };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stages, NULL, &ia, NULL, &vp, &rs, &ms, NULL,
                                         &blend, &dy, pl };
    VkPipeline pipe;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe));
    vkDestroyShaderModule(c.device, vs, NULL);
    vkDestroyShaderModule(c.device, fs, NULL);
    vkDestroyPipelineLayout(c.device, pl, NULL);
    memset(entry, 0xAA, sizeof(entry)); memset(stages, 0xAA, sizeof(stages)); memset(&ia, 0xAA, sizeof(ia)); memset(&rs, 0xAA, sizeof(rs));
    memset(&ba, 0xAA, sizeof(ba)); memset(&blend, 0xAA, sizeof(blend)); memset(dyn, 0xAA, sizeof(dyn)); memset(&attachment, 0xAA, sizeof(attachment));

    static const float pos[3][2] = { { -1, -1 }, { 3, -1 }, { -1, 3 } };
    struct vkbuf interleaved = vkctx_buffer(&c, 3 * 24, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    struct vkbuf positions = vkctx_buffer(&c, 3 * 8, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    struct vkbuf tints = vkctx_buffer(&c, 3 * 4, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    struct vkbuf instances = vkctx_buffer(&c, 2 * 4, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    for (int i = 0; i < 3; i++) {
        float *v = (float *)interleaved.map + i * 6;
        v[0] = 1; v[1] = 0; v[2] = 0; v[3] = 1;    /* red, before the position */
        memcpy(v + 4, pos[i], 8);
        memcpy((float *)positions.map + 2 * i, pos[i], 8);
        memcpy((uint8_t *)tints.map + 4 * i, (uint8_t[4]){ 0, 255, 0, 255 }, 4);    /* green */
    }
    /* Instances 0 and 1 use the first tint, 2 and 3 the second: the last instance drawn is blue. */
    memcpy(instances.map, (uint8_t[8]){ 255, 255, 255, 255, 0, 0, 255, 255 }, 8);

    static const uint8_t expected[DRAWS][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 0, 0, 0, 255 } };
    static const char *const names[DRAWS] = { "interleaved", "a buffer each", "a tint per two instances", "no tint attribute" };
    for (int round = 0; round < 2; round++) {
        for (int d = 0; d < DRAWS; d++) {
            struct vkimg img = vkctx_image(&c, rgba, W, H, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
            VkCommandBuffer cb = vkctx_begin(&c);
            vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            vkctx_begin_rendering(cb, &img);
            VkBuffer buffers[2] = { d ? positions.buffer : interleaved.buffer, d == 2 ? instances.buffer : tints.buffer };
            VkDeviceSize zero[2] = { 0, 0 };
            VkVertexInputBindingDescription2EXT b[2];
            VkVertexInputAttributeDescription2EXT a[2];
            uint32_t count = d == 1 || d == 2 ? 2 : 1;
            b[0] = binding(0, d ? 8 : 24, VK_VERTEX_INPUT_RATE_VERTEX, 1);
            a[0] = attribute(0, 0, VK_FORMAT_R32G32_SFLOAT, d ? 0 : 16);
            b[1] = d == 2 ? binding(1, 4, VK_VERTEX_INPUT_RATE_INSTANCE, 2) : binding(1, 4, VK_VERTEX_INPUT_RATE_VERTEX, 1);
            a[1] = d ? attribute(1, 1, VK_FORMAT_R8G8B8A8_UNORM, 0) : attribute(1, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 0);
            if (d & 1) setVertexInput(cb, count, b, d == 3 ? 1 : 2, a);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            if (!(d & 1)) setVertexInput(cb, count, b, d == 3 ? 1 : 2, a);
            vkCmdBindVertexBuffers(cb, 0, 2, buffers, zero);
            vkCmdDraw(cb, 3, d == 2 ? 4 : 1, 0, 0);
            vkCmdEndRendering(cb);
            vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
            vkctx_submit(&c, cb);
            const uint8_t *px = rb.map;
            int ok = 1;
            /* Alpha without an attribute may be 0 or 1. */
            for (uint32_t i = 0; i < W * H; i++)
                if (memcmp(px + i * 4, expected[d], 3) || (px[i * 4 + 3] != 255 && !(d == 3 && px[i * 4 + 3] == 0))) ok = 0;
            if (!ok) printf("round %d: pixel %u %u %u %u\n", round, px[0], px[1], px[2], px[3]);
            EXPECT_EQ(names[d], ok, 1);
        }
    }
    vkDestroyPipeline(c.device, pipe, NULL);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
