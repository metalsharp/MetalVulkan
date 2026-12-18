/* GPU test: a vertex whose position has an infinite W drops its triangles. DOOM Eternal drops the parts of its
 * liquid surfaces without liquid this way. An Apple GPU takes the infinity as a very large W and stretches the
 * triangle from the other corners to the edge of the screen, which is right only for a W that is finite. */
#include "vkcommon.h"

#define W 64

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    struct vkctx c;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    v13.dynamicRendering = VK_TRUE;
    f2.pNext = &v13;
    static const char *const de[] = { "VK_KHR_portability_subset" };
    vkctx_init(&c, &f2, de, 1);
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 16 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 0, NULL, 1, &pcr };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    snprintf(path, sizeof(path), "%s/infpos_vert.spv", dir);
    VkShaderModule vs = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/infpos_frag.spv", dir);
    VkShaderModule fs = vkctx_shader(&c, path);
    VkPipelineColorBlendAttachmentState att = { 0 };
    att.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &att };
    VkPipeline pipe = vkctx_graphics_pipeline(&c, pl, vs, fs, VK_FORMAT_R8G8B8A8_UNORM, &blend, NULL);

    static const char *const kinds[3] = { "infinite", "very far", "finite" };
    for (int kind = 0; kind < 3; kind++)
        for (int count = 1; count <= 3; count++)
        {
            struct vkimg img = vkctx_image(&c, VK_FORMAT_R8G8B8A8_UNORM, W, W, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            VkCommandBuffer cb = vkctx_begin(&c);
            vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            VkClearColorValue black = { { 0, 0, 0, 0 } };
            VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cb, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
            vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            vkctx_begin_rendering(cb, &img);
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
            float pc[4] = { kind / 255.0f, count / 255.0f, 0, 0 };
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), pc);
            vkCmdDraw(cb, 3, 1, 0, 0);
            vkCmdEndRendering(cb);
            vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
            vkctx_submit(&c, cb);
            int covered = 0;
            for (int i = 0; i < W * W; i++)
                covered += ((uint8_t *)rb.map)[i * 4] > 127;
            char what[96];
            printf("%s, %d corner(s): %d pixels\n", kinds[kind], count, covered);
            snprintf(what, sizeof(what), "%s, %d corner(s): drawn", kinds[kind], count);
            /* Two far corners leave a triangle without an area; one leaves a strip to the edge. */
            EXPECT_EQ(what, covered > 0, kind == 2 || (kind == 1 && count == 1));
        }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
