/* GPU test: VK_EXT_descriptor_heap in a graphics pipeline. The fragment shader samples an image and a sampler through
 * the heaps' own variables and takes a uniform buffer from push data. The draw must give the right color, and creating
 * the pipeline mustn't log an error: a fragment shader also converts early, beside the vertex shader, and that has to
 * know about the heaps too.
 *   heapdraw <dir with fullscreen_vert.spv and heapdraw_spvasm.spv>
 * The shader needs a spirv-as that knows SPV_EXT_descriptor_heap; without it, the test does nothing. */
#include "vkcommon.h"
#include <fcntl.h>
#include <unistd.h>

#define HEAP_USAGE (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT)

static VkDeviceAddress address_of(struct vkctx *c, struct vkbuf *b)
{
    VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b->buffer };
    return vkGetBufferDeviceAddress(c->device, &info);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char vsPath[1024], fsPath[1024];
    snprintf(vsPath, sizeof(vsPath), "%s/fullscreen_vert.spv", dir);
    snprintf(fsPath, sizeof(fsPath), "%s/heapdraw_spvasm.spv", dir);
    if (access(fsPath, R_OK)) {
        printf("skipped: no heapdraw_spvasm.spv\n");
        return 0;
    }

    VkPhysicalDeviceDescriptorHeapFeaturesEXT heapf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT };
    VkPhysicalDeviceShaderUntypedPointersFeaturesKHR untyped = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_UNTYPED_POINTERS_FEATURES_KHR, &heapf };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &untyped };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13 };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    heapf.descriptorHeap = VK_TRUE;
    untyped.shaderUntypedPointers = VK_TRUE;
    v12.bufferDeviceAddress = VK_TRUE;
    v12.runtimeDescriptorArray = VK_TRUE;
    v13.synchronization2 = VK_TRUE;
    v13.maintenance4 = VK_TRUE;
    v13.dynamicRendering = VK_TRUE;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_EXT_descriptor_heap", "VK_KHR_shader_untyped_pointers",
                                      "VK_KHR_maintenance5" };
    struct vkctx c;
    vkctx_init(&c, &f2, de, 4);
    VkPhysicalDeviceDescriptorHeapPropertiesEXT props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &props };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);

#define GET(name) PFN_##name name = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)
    GET(vkWriteResourceDescriptorsEXT);
    GET(vkWriteSamplerDescriptorsEXT);
    GET(vkCmdBindResourceHeapEXT);
    GET(vkCmdBindSamplerHeapEXT);
    GET(vkCmdPushDataEXT);

    struct vkbuf resources = vkctx_buffer(&c, 4096, HEAP_USAGE), samplers = vkctx_buffer(&c, 4096, HEAP_USAGE);
    memset(resources.map, 0, 4096);
    memset(samplers.map, 0, 4096);
    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    struct vkimg tex = vkctx_image(&c, format, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    struct vkimg target = vkctx_image(&c, format, 4, 4, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkImageViewCreateInfo view = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, tex.image, VK_IMAGE_VIEW_TYPE_2D, format, { 0 },
                                   { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageDescriptorInfoEXT ii = { VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT, NULL, &view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkResourceDescriptorInfoEXT res = { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, { .pImage = &ii } };
    VkHostAddressRangeEXT resDst = { (char *)resources.map + 3 * props.imageDescriptorSize, props.imageDescriptorSize };
    CHECK(vkWriteResourceDescriptorsEXT(c.device, 1, &res, &resDst));
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkHostAddressRangeEXT smpDst = { (char *)samplers.map + 2 * props.samplerDescriptorSize, props.samplerDescriptorSize };
    CHECK(vkWriteSamplerDescriptorsEXT(c.device, 1, &sci, &smpDst));

    /* The fragment shader's uniform buffer is in push data. */
    VkDescriptorSetAndBindingMappingEXT map = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT };
    map.bindingCount = 1;
    map.resourceMask = VK_SPIRV_RESOURCE_TYPE_ALL_EXT;
    map.source = VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_DATA_EXT;
    VkShaderDescriptorSetAndBindingMappingInfoEXT mi = { VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT, NULL, 1, &map };
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &mi, 0, VK_SHADER_STAGE_VERTEX_BIT, vkctx_shader(&c, vsPath), "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &mi, 0, VK_SHADER_STAGE_FRAGMENT_BIT, vkctx_shader(&c, fsPath), "main", NULL },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState att = { 0 };
    att.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, VK_LOGIC_OP_CLEAR, 1, &att };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &format };
    VkPipelineCreateFlags2CreateInfo flags = { VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO, &ri, VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &flags, 0, 2, stages, &vi, &ia, NULL, &vp, &rs, &ms, NULL,
                                         &blend, &dy, VK_NULL_HANDLE };

    /* What creating the pipeline logs. */
    char logPath[] = "/tmp/heapdraw.XXXXXX";
    int logFile = mkstemp(logPath), saved = dup(2);
    unlink(logPath);
    fflush(stderr);
    dup2(logFile, 2);
    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe);
    fflush(stderr);
    dup2(saved, 2);
    char log[4096] = { 0 };
    pread(logFile, log, sizeof(log) - 1, 0);
    if (strstr(log, "mvk-error")) {
        printf("FAIL: creating the pipeline logged: %s\n", log);
        failures++;
    }
    EXPECT_EQ("vkCreateGraphicsPipelines", r, VK_SUCCESS);
    if (r != VK_SUCCESS)
        return 1;

    VkCommandBuffer cb = vkctx_begin(&c);
    VkClearColorValue color = { .float32 = { 1.0f, 0.5f, 0.25f, 1.0f } }, black = { .float32 = { 0 } };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkctx_barrier(cb, tex.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkctx_barrier(cb, target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdClearColorImage(cb, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    vkCmdClearColorImage(cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    vkctx_barrier(cb, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vkctx_barrier(cb, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vkctx_begin_rendering(cb, &target);
    VkBindHeapInfoEXT rbind = { VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT, NULL, { address_of(&c, &resources), 4096 }, 0, 0 };
    VkBindHeapInfoEXT sbind = { VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT, NULL, { address_of(&c, &samplers), 4096 }, 0, 0 };
    vkCmdBindResourceHeapEXT(cb, &rbind);
    vkCmdBindSamplerHeapEXT(cb, &sbind);
    float scale[4] = { 1.0f, 0.5f, 2.0f, 1.0f };
    VkPushDataInfoEXT pdi = { VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT, NULL, 0, { scale, sizeof(scale) } };
    vkCmdPushDataEXT(cb, &pdi);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    vkctx_barrier(cb, target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf out = vkctx_readback(&c, cb, &target, 4);
    vkctx_submit(&c, cb);
    const uint8_t want[4] = { 255, 64, 128, 255 }, *got = out.map;
    for (uint32_t i = 0; i < 64; i++)
        if (abs(got[i] - want[i % 4]) > 1 && failures++ < 20)
            printf("FAIL pixel %u channel %u: got %u want %u\n", i / 4, i % 4, got[i], want[i % 4]);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
