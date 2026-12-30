// A pixel shader that writes its depth, converted by Metal Shader Converter and drawn with a depth attachment and
// without one: Direct3D drops the depth where there is nothing to write it to, and the pipeline draws its color.
//   depthtest <tri_vs.dxil> <depth_ps.dxil>     (linked with libMoltenVK.dylib; libmetalirconverter.dylib next to it)
#include "../vk/vkcommon.h"

// A blob as VKD3D-Proton writes them, version 2 (docs/MSC-BRIDGE-CONTRACT.md in MetalSharp-Wine), with an empty root signature.
static VkShaderModule load(struct vkctx *c, const char *path, uint32_t stage)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    uint32_t size = (uint32_t)ftell(f), padded = (size + 3) & ~3u;
    fseek(f, 0, SEEK_SET);
    size_t total = 40 + padded + 16;
    uint32_t *blob = calloc(1, total);
    const uint32_t header[10] = { 0x4D534358, 2, stage, 40, size, 40 + padded, 16, 0xFFFFFFFFu, 0, 0 };
    memcpy(blob, header, sizeof(header));
    if (fread((char *)blob + 40, 1, size, f) != size) { perror(path); exit(2); }
    fclose(f);
    VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, total, blob };
    VkShaderModule m;
    CHECK(vkCreateShaderModule(c->device, &ci, NULL, &m));
    free(blob);
    return m;
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: depthtest tri_vs.dxil depth_ps.dxil\n"); return 2; }
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    v13.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    struct vkctx c;
    vkctx_init(&c, &f2, NULL, 0);
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &layout));
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, load(&c, argv[1], 1), "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, load(&c, argv[2], 2), "main", NULL },
    };
    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM, depth_format = VK_FORMAT_D32_SFLOAT;

    /* Without the depth first: once Metal has compiled the shader for a depth attachment, it doesn't refuse it without one. */
    for (int k = 0; k < 3; k++)
    {
        const int has_depth = k == 1;
        VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
        VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
        VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
        VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
        VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
        ds.depthTestEnable = ds.depthWriteEnable = has_depth;
        ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
        VkPipelineColorBlendAttachmentState ba = { 0 };
        ba.colorWriteMask = 0xf;
        VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &ba };
        VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
        VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
        VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &format, has_depth ? depth_format : VK_FORMAT_UNDEFINED };
        VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stages, &vi, &ia, NULL, &vp, &rs, &ms, &ds,
                                             &blend, &dy, layout };
        VkPipeline pipe = VK_NULL_HANDLE;
        EXPECT_EQ(has_depth ? "pipeline with a depth attachment" : "pipeline without a depth attachment",
                  vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe), VK_SUCCESS);
        if (!pipe) continue;

        struct vkimg img = vkctx_image(&c, format, 8, 8, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        VkImageCreateInfo dci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, 0, VK_IMAGE_TYPE_2D, depth_format, { 8, 8, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT,
                                  VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
        VkImage depth;
        CHECK(vkCreateImage(c.device, &dci, NULL, &depth));
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(c.device, depth, &req);
        VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, vkctx_memory_type(&c, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
        VkDeviceMemory memory;
        CHECK(vkAllocateMemory(c.device, &mai, NULL, &memory));
        CHECK(vkBindImageMemory(c.device, depth, memory, 0));
        VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, depth, VK_IMAGE_VIEW_TYPE_2D, depth_format, { 0 }, { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
        VkImageView view;
        CHECK(vkCreateImageView(c.device, &vci, NULL, &view));

        VkCommandBuffer cb = vkctx_begin(&c);
        vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkImageMemoryBarrier db = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                                    VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, depth, { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &db);
        VkRenderingAttachmentInfo color = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, img.view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingAttachmentInfo da = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, view, VK_IMAGE_LAYOUT_GENERAL };
        da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE; da.clearValue.depthStencil.depth = 1.0f;
        VkRenderingInfo rinfo = { VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, { { 0, 0 }, { 8, 8 } }, 1, 0, 1, &color, has_depth ? &da : NULL };
        vkCmdBeginRendering(cb, &rinfo);
        VkViewport v = { 0, 0, 8, 8, 0, 1 };
        VkRect2D s = { { 0, 0 }, { 8, 8 } };
        vkCmdSetViewport(cb, 0, 1, &v);
        vkCmdSetScissor(cb, 0, 1, &s);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdDraw(cb, 3, 1, 0, 0);
        vkCmdEndRendering(cb);
        vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
        struct vkbuf depths = vkctx_buffer(&c, 8 * 8 * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        VkBufferImageCopy r = { 0, 0, 0, { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 }, { 0, 0, 0 }, { 8, 8, 1 } };
        if (has_depth) vkCmdCopyImageToBuffer(cb, depth, VK_IMAGE_LAYOUT_GENERAL, depths.buffer, 1, &r);
        vkctx_submit(&c, cb);
        const float *d = depths.map;
        for (int i = 0; i < 64; i++)
        {
            EXPECT_EQ(has_depth ? "pixel with a depth attachment" : "pixel without a depth attachment", ((uint32_t *)rb.map)[i], 0xff00ff00u);
            if (has_depth) EXPECT_EQ("the shader's depth", d[i] == 0.25f, 1);
        }
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
