/* GPU test: VK_EXT_custom_resolve. Draws a color per sample into a 4x image and resolves it, within the same rendering,
 * with a fragment shader that keeps the largest sample. */
#include "vkcommon.h"
#include <math.h>

#define SIZE 16
static const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;

int main(int argc, char **argv)
{
    struct vkctx c;
    char path[1024];
    const char *dir = argc > 1 ? argv[1] : ".";
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_dynamic_rendering_local_read", "VK_EXT_custom_resolve" };
    VkPhysicalDeviceCustomResolveFeaturesEXT cr = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_RESOLVE_FEATURES_EXT, NULL, VK_TRUE };
    VkPhysicalDeviceDynamicRenderingLocalReadFeaturesKHR lr = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_LOCAL_READ_FEATURES_KHR, &cr, VK_TRUE };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &lr };
    v13.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    f2.features.sampleRateShading = VK_TRUE;
    vkctx_init(&c, &f2, de, 3);
    PFN_vkCmdBeginCustomResolveEXT beginResolve = (PFN_vkCmdBeginCustomResolveEXT)vkGetDeviceProcAddr(c.device, "vkCmdBeginCustomResolveEXT");
    if (!beginResolve) { printf("FAIL: missing vkCmdBeginCustomResolveEXT\n"); return 1; }

    struct vkimg dst = vkctx_image(&c, format, SIZE, SIZE, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, format, { SIZE, SIZE, 1 }, 1, 1, VK_SAMPLE_COUNT_4_BIT,
                              VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT, VK_SHARING_MODE_EXCLUSIVE };
    VkImage ms;
    CHECK(vkCreateImage(c.device, &ici, NULL, &ms));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(c.device, ms, &req);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, vkctx_memory_type(&c, req.memoryTypeBits, 0) };
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(c.device, &mai, NULL, &mem));
    CHECK(vkBindImageMemory(c.device, ms, mem, 0));
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, ms, VK_IMAGE_VIEW_TYPE_2D, format, { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageView ms_view;
    CHECK(vkCreateImageView(c.device, &vci, NULL, &ms_view));

    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo slci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &bind };
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(c.device, &slci, NULL, &set_layout));
    VkPipelineLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(c.device, &lci, NULL, &layout));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1 };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(c.device, &dpci, NULL, &pool));
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &set_layout };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsai, &set));
    VkDescriptorImageInfo ii = { VK_NULL_HANDLE, ms_view, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, &ii, NULL, NULL };
    vkUpdateDescriptorSets(c.device, 1, &w, 0, NULL);

    snprintf(path, sizeof(path), "%s/fullscreen_vert.spv", dir);
    VkShaderModule vs = vkctx_shader(&c, path), fs[2];
    snprintf(path, sizeof(path), "%s/customresolve_ms_frag.spv", dir);
    fs[0] = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/customresolve_frag.spv", dir);
    fs[1] = vkctx_shader(&c, path);
    VkPipeline pipelines[2];
    for (int i = 0; i < 2; i++) {
        VkPipelineShaderStageCreateInfo stages[2] = {
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL },
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs[i], "main", NULL },
        };
        VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        VkViewport v = { 0, 0, SIZE, SIZE, 0, 1 };
        VkRect2D s = { { 0, 0 }, { SIZE, SIZE } };
        VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, &v, 1, &s };
        VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rs.lineWidth = 1.0f;
        /* The resolve pipeline draws into the resolve attachment, which has one sample. */
        VkPipelineMultisampleStateCreateInfo mss = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, i ? VK_SAMPLE_COUNT_1_BIT : VK_SAMPLE_COUNT_4_BIT };
        VkPipelineColorBlendAttachmentState att = { 0 };
        att.colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &att };
        VkCustomResolveCreateInfoEXT cri = { VK_STRUCTURE_TYPE_CUSTOM_RESOLVE_CREATE_INFO_EXT, NULL, i ? VK_TRUE : VK_FALSE, 1, &format };
        VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, &cri, 0, 1, &format };
        VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stages, &vi, &ia, NULL, &vp, &rs, &mss, NULL, &blend, NULL, layout };
        CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipelines[i]));
    }

    VkCommandBuffer cb = vkctx_begin(&c);
    vkctx_barrier(cb, ms, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    vkctx_barrier(cb, dst.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    VkRenderingAttachmentInfo att = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, ms_view, VK_IMAGE_LAYOUT_GENERAL, VK_RESOLVE_MODE_CUSTOM_BIT_EXT,
                                      dst.view, VK_IMAGE_LAYOUT_GENERAL, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE };
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, VK_RENDERING_CUSTOM_RESOLVE_BIT_EXT, { { 0, 0 }, { SIZE, SIZE } }, 1, 0, 1, &att };
    vkCmdBeginRendering(cb, &ri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[0]);
    vkCmdDraw(cb, 3, 1, 0, 0);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_INPUT_ATTACHMENT_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 1, &mb, 0, NULL, 0, NULL);
    VkBeginCustomResolveInfoEXT bri = { VK_STRUCTURE_TYPE_BEGIN_CUSTOM_RESOLVE_INFO_EXT };
    beginResolve(cb, &bri);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines[1]);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vkctx_barrier(cb, dst.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf rb = vkctx_readback(&c, cb, &dst, 4);
    vkctx_submit(&c, cb);

    const uint8_t *p = rb.map;
    static const float want[4] = { 1.0f, 0.5f, 0.75f, 1.0f };
    int bad = 0;
    for (int i = 0; i < SIZE * SIZE; i++)
        for (int k = 0; k < 4; k++) bad += fabsf(p[4 * i + k] - want[k] * 255.0f) > 1.01f;
    if (bad) printf("first pixel %d %d %d %d\n", p[0], p[1], p[2], p[3]);
    EXPECT_EQ("channels that aren't the largest sample", bad, 0);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
