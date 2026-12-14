/* GPU test: VK_EXT_graphics_pipeline_library, VK_KHR_pipeline_binary and VK_EXT_blend_operation_advanced.
 * Links a pipeline from four libraries, builds it again from its binary's data, and draws with both; then blends with
 * the multiply operation, also through libraries. */
#include "vkcommon.h"
#include <math.h>

#define SIZE 16

static struct vkctx c;
static VkPipelineLayout layout;
static const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;

static void expect_color(const char *what, struct vkimg *img, const float want[4])
{
    VkCommandBuffer cb = vkctx_begin(&c);
    vkctx_barrier(cb, img->image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf b = vkctx_readback(&c, cb, img, 4);
    vkctx_barrier(cb, img->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vkctx_submit(&c, cb);
    const uint8_t *p = b.map;
    int bad = 0;
    for (int i = 0; i < SIZE * SIZE; i++)
        for (int k = 0; k < 4; k++) bad += fabsf(p[4 * i + k] - want[k] * 255.0f) > 1.01f;
    if (bad) printf("%s: first pixel %d %d %d %d\n", what, p[0], p[1], p[2], p[3]);
    EXPECT_EQ(what, bad, 0);
}

static void draw(struct vkimg *img, VkPipeline pipeline, const float color[4], int first)
{
    VkCommandBuffer cb = vkctx_begin(&c);
    if (first) vkctx_barrier(cb, img->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vkctx_begin_rendering(cb, img);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16, color);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vkctx_submit(&c, cb);
}

/* Four libraries, linked. */
static VkPipeline link_pipeline(VkShaderModule vs, VkShaderModule fs, const VkPipelineColorBlendStateCreateInfo *blend, VkPipelineCreateFlags2KHR flags)
{
    static const VkGraphicsPipelineLibraryFlagsEXT parts[4] = {
        VK_GRAPHICS_PIPELINE_LIBRARY_VERTEX_INPUT_INTERFACE_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_PRE_RASTERIZATION_SHADERS_BIT_EXT,
        VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_SHADER_BIT_EXT, VK_GRAPHICS_PIPELINE_LIBRARY_FRAGMENT_OUTPUT_INTERFACE_BIT_EXT };
    VkPipelineShaderStageCreateInfo vstage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL };
    VkPipelineShaderStageCreateInfo fstage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", NULL };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    VkPipeline libraries[4], linked;
    for (int i = 0; i < 4; i++) {
        VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, i == 3, i == 3 ? &format : NULL };
        VkGraphicsPipelineLibraryCreateInfoEXT li = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_LIBRARY_CREATE_INFO_EXT, &ri, parts[i] };
        VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &li, VK_PIPELINE_CREATE_LIBRARY_BIT_KHR };
        if (i == 0) { gpi.pVertexInputState = &vi; gpi.pInputAssemblyState = &ia; }
        if (i == 1) { gpi.stageCount = 1; gpi.pStages = &vstage; gpi.pViewportState = &vp; gpi.pRasterizationState = &rs; gpi.pDynamicState = &dy; }
        if (i == 2) { gpi.stageCount = 1; gpi.pStages = &fstage; gpi.pDepthStencilState = &ds; gpi.pMultisampleState = &ms; }
        if (i == 3) { gpi.pColorBlendState = blend; gpi.pMultisampleState = &ms; }
        if (i == 1 || i == 2) gpi.layout = layout;
        CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &libraries[i]));
    }
    VkPipelineCreateFlags2CreateInfoKHR f2 = { VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO_KHR, NULL, flags };
    VkPipelineLibraryCreateInfoKHR pl = { VK_STRUCTURE_TYPE_PIPELINE_LIBRARY_CREATE_INFO_KHR, &f2, 4, libraries };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &pl };
    gpi.layout = layout;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &linked));
    for (int i = 0; i < 4; i++) vkDestroyPipeline(c.device, libraries[i], NULL);
    return linked;
}

int main(int argc, char **argv)
{
    char path[1024];
    const char *dir = argc > 1 ? argv[1] : ".";
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_pipeline_library", "VK_EXT_graphics_pipeline_library", "VK_KHR_maintenance5",
                                      "VK_KHR_pipeline_binary", "VK_EXT_blend_operation_advanced" };
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT gpl = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT, NULL, VK_TRUE };
    VkPhysicalDeviceMaintenance5FeaturesKHR m5 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR, &gpl, VK_TRUE };
    VkPhysicalDevicePipelineBinaryFeaturesKHR pb = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR, &m5, VK_TRUE };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &pb };
    v13.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    vkctx_init(&c, &f2, de, 6);
    VkPushConstantRange range = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16 };
    VkPipelineLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 0, NULL, 1, &range };
    CHECK(vkCreatePipelineLayout(c.device, &lci, NULL, &layout));
    snprintf(path, sizeof(path), "%s/fullscreen_vert.spv", dir);
    VkShaderModule vs = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/solid_frag.spv", dir);
    VkShaderModule fs = vkctx_shader(&c, path);

    /* Linked from libraries */
    VkPipelineColorBlendAttachmentState att = { 0 };
    att.colorWriteMask = 15;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &att };
    VkPipeline linked = link_pipeline(vs, fs, &blend, VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR);
    struct vkimg img = vkctx_image(&c, format, SIZE, SIZE, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    static const float a[4] = { 0.2f, 0.4f, 0.6f, 1.0f }, b[4] = { 1.0f, 0.5f, 0.0f, 1.0f };
    draw(&img, linked, a, 1);
    expect_color("linked pipeline", &img, a);

    /* Its binary, through the data an app stores */
#define DEV(fn) PFN_##fn p_##fn = (PFN_##fn)vkGetDeviceProcAddr(c.device, #fn); if (!p_##fn) { printf("FAIL: missing " #fn "\n"); return 1; }
    DEV(vkCreatePipelineBinariesKHR) DEV(vkGetPipelineBinaryDataKHR) DEV(vkDestroyPipelineBinaryKHR) DEV(vkReleaseCapturedPipelineDataKHR)
    VkPipelineBinaryCreateInfoKHR bci = { VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR, NULL, NULL, linked, NULL };
    VkPipelineBinaryHandlesInfoKHR handles = { VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR };
    CHECK(p_vkCreatePipelineBinariesKHR(c.device, &bci, NULL, &handles));
    uint32_t count = handles.pipelineBinaryCount;
    EXPECT_EQ("pipeline has binaries", count > 0 && count <= 8, 1);
    if (count == 0 || count > 8) return 1;
    VkPipelineBinaryKHR binaries[8], restored[8];
    VkPipelineBinaryKeyKHR keys[8];
    VkPipelineBinaryDataKHR data[8];
    handles.pPipelineBinaries = binaries;
    CHECK(p_vkCreatePipelineBinariesKHR(c.device, &bci, NULL, &handles));
    for (uint32_t i = 0; i < count; i++) {
        VkPipelineBinaryDataInfoKHR di = { VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR, NULL, binaries[i] };
        keys[i] = (VkPipelineBinaryKeyKHR){ VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR };
        data[i].dataSize = 0;
        CHECK(p_vkGetPipelineBinaryDataKHR(c.device, &di, &keys[i], &data[i].dataSize, NULL));
        data[i].pData = malloc(data[i].dataSize);
        CHECK(p_vkGetPipelineBinaryDataKHR(c.device, &di, &keys[i], &data[i].dataSize, data[i].pData));
        p_vkDestroyPipelineBinaryKHR(c.device, binaries[i], NULL);
    }
    VkReleaseCapturedPipelineDataInfoKHR release = { VK_STRUCTURE_TYPE_RELEASE_CAPTURED_PIPELINE_DATA_INFO_KHR, NULL, linked };
    CHECK(p_vkReleaseCapturedPipelineDataKHR(c.device, &release, NULL));
    vkDestroyPipeline(c.device, linked, NULL);
    VkPipelineBinaryKeysAndDataKHR kd = { count, keys, data };
    bci = (VkPipelineBinaryCreateInfoKHR){ VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR, NULL, &kd };
    handles.pPipelineBinaries = restored;
    CHECK(p_vkCreatePipelineBinariesKHR(c.device, &bci, NULL, &handles));
    /* The pipeline's state as usual, but the shaders' code comes from the binaries. */
    VkPipelineBinaryInfoKHR bi = { VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR, NULL, count, restored };
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, &bi, 0, 1, &format };
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, VK_NULL_HANDLE, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, VK_NULL_HANDLE, "main", NULL },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stages, &vi, &ia, NULL, &vp, &rs, &ms, NULL, &blend, &dy, layout };
    VkPipeline from_binary;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &from_binary));
    draw(&img, from_binary, b, 0);
    expect_color("pipeline from its binary's data", &img, b);

    /* Multiply: opaque over opaque gives the product of the colors. */
    VkPipelineColorBlendAdvancedStateCreateInfoEXT adv = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_ADVANCED_STATE_CREATE_INFO_EXT, NULL, VK_TRUE, VK_TRUE,
                                                           VK_BLEND_OVERLAP_UNCORRELATED_EXT };
    att.blendEnable = VK_TRUE;
    att.colorBlendOp = att.alphaBlendOp = VK_BLEND_OP_MULTIPLY_EXT;
    blend.pNext = &adv;
    VkPipeline plain = vkctx_graphics_pipeline(&c, layout, vs, fs, format, &blend, NULL);
    static const float ab[4] = { 0.2f, 0.2f, 0.0f, 1.0f }, aab[4] = { 0.04f, 0.08f, 0.0f, 1.0f };
    draw(&img, plain, a, 0);
    expect_color("multiply", &img, ab);
    draw(&img, link_pipeline(vs, fs, &blend, 0), a, 0);
    expect_color("multiply through libraries", &img, aab);

    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
