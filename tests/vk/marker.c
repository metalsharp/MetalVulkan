/* GPU test: VK_AMD_buffer_marker, VK_EXT_shader_module_identifier and VK_EXT_depth_bias_control.
 * A marker written inside a render pass ends the Metal render pass and starts it again: the attachment keeps what
 * was rendered before the marker, and what comes after lands too. Markers are written in command order.
 * Shader module identifiers are the same for the same SPIR-V whether taken from a module or its create info, differ
 * for different SPIR-V, and a pipeline given only an identifier needs compiling. */
#include "vkcommon.h"

static void clear_rect(VkCommandBuffer cb, const float color[4], int32_t x, uint32_t width, uint32_t height)
{
    VkClearAttachment ca = { VK_IMAGE_ASPECT_COLOR_BIT, 0, { .color = { .float32 = { color[0], color[1], color[2], color[3] } } } };
    VkClearRect cr = { { { x, 0 }, { width, height } }, 0, 1 };
    vkCmdClearAttachments(cb, 1, &ca, 1, &cr);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    struct vkctx c;
    VkPhysicalDeviceDepthBiasControlFeaturesEXT bias = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_BIAS_CONTROL_FEATURES_EXT };
    VkPhysicalDeviceShaderModuleIdentifierFeaturesEXT ident = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_MODULE_IDENTIFIER_FEATURES_EXT, &bias };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &ident };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };

    /* The features are reported before the device is made. */
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "mvktest", 1, "mvktest", 1, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app };
    VkInstance probe;
    CHECK(vkCreateInstance(&ici, NULL, &probe));
    uint32_t n = 1;
    VkPhysicalDevice pd;
    CHECK(vkEnumeratePhysicalDevices(probe, &n, &pd));
    vkGetPhysicalDeviceFeatures2(pd, &f2);
    VkPhysicalDeviceShaderModuleIdentifierPropertiesEXT identProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_MODULE_IDENTIFIER_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &identProps };
    vkGetPhysicalDeviceProperties2(pd, &p2);
    vkDestroyInstance(probe, NULL);
    EXPECT_EQ("shaderModuleIdentifier", ident.shaderModuleIdentifier, 1);
    EXPECT_EQ("depthBiasControl", bias.depthBiasControl, 1);
    uint32_t uuidBits = 0;
    for (int i = 0; i < VK_UUID_SIZE; i++)
        uuidBits |= identProps.shaderModuleIdentifierAlgorithmUUID[i];
    EXPECT_EQ("identifier algorithm UUID set", uuidBits != 0, 1);

    static const char *const de[] = { "VK_KHR_portability_subset", "VK_AMD_buffer_marker", "VK_EXT_shader_module_identifier",
                                      "VK_EXT_depth_bias_control" };
    v13.dynamicRendering = VK_TRUE;
    v13.pipelineCreationCacheControl = VK_TRUE;
    bias.leastRepresentableValueForceUnormRepresentation = bias.floatRepresentation = bias.depthBiasExact = VK_FALSE;
    vkctx_init(&c, &f2, de, 4);

    PFN_vkCmdWriteBufferMarkerAMD writeMarker = (PFN_vkCmdWriteBufferMarkerAMD)vkGetDeviceProcAddr(c.device, "vkCmdWriteBufferMarkerAMD");
    PFN_vkCmdWriteBufferMarker2AMD writeMarker2 = (PFN_vkCmdWriteBufferMarker2AMD)vkGetDeviceProcAddr(c.device, "vkCmdWriteBufferMarker2AMD");
    PFN_vkGetShaderModuleIdentifierEXT getIdent = (PFN_vkGetShaderModuleIdentifierEXT)vkGetDeviceProcAddr(c.device, "vkGetShaderModuleIdentifierEXT");
    PFN_vkGetShaderModuleCreateInfoIdentifierEXT getInfoIdent =
        (PFN_vkGetShaderModuleCreateInfoIdentifierEXT)vkGetDeviceProcAddr(c.device, "vkGetShaderModuleCreateInfoIdentifierEXT");
    PFN_vkCmdSetDepthBias2EXT setDepthBias2 = (PFN_vkCmdSetDepthBias2EXT)vkGetDeviceProcAddr(c.device, "vkCmdSetDepthBias2EXT");
    if (!writeMarker || !writeMarker2 || !getIdent || !getInfoIdent || !setDepthBias2) {
        printf("FAIL missing entry points\n");
        return 1;
    }

    /* Markers in and around a render pass that is cleared red, then green on the left, then blue on the right. */
    static const float red[4] = { 1, 0, 0, 1 }, green[4] = { 0, 1, 0, 1 }, blue[4] = { 0, 0, 1, 1 };
    struct vkbuf markers = vkctx_buffer(&c, 64, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    memset(markers.map, 0, 64);
    struct vkimg img = vkctx_image(&c, VK_FORMAT_R8G8B8A8_UNORM, 16, 16, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    VkCommandBuffer cb = vkctx_begin(&c);
    writeMarker(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, markers.buffer, 0, 0x1111);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo att = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, img.view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.clearValue.color = (VkClearColorValue){ .float32 = { red[0], red[1], red[2], red[3] } };
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, { { 0, 0 }, { 16, 16 } }, 1, 0, 1, &att };
    vkCmdBeginRendering(cb, &ri);
    VkDepthBiasInfoEXT dbi = { VK_STRUCTURE_TYPE_DEPTH_BIAS_INFO_EXT, NULL, 1.0f, 0.0f, 1.0f };
    setDepthBias2(cb, &dbi);
    writeMarker(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, markers.buffer, 4, 0x2222);
    clear_rect(cb, green, 0, 8, 16);
    writeMarker2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, markers.buffer, 8, 0x3333);
    clear_rect(cb, blue, 8, 8, 16);
    writeMarker(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, markers.buffer, 4, 0x4444);
    vkCmdEndRendering(cb);
    writeMarker2(cb, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, markers.buffer, 12, 0x5555);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
    vkctx_submit(&c, cb);
    const uint32_t *m = markers.map;
    EXPECT_EQ("marker before rendering", m[0], 0x1111);
    EXPECT_EQ("marker overwritten in rendering", m[1], 0x4444);
    EXPECT_EQ("marker2 in rendering", m[2], 0x3333);
    EXPECT_EQ("marker2 after rendering", m[3], 0x5555);
    const uint32_t *px = rb.map;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            char what[64];
            snprintf(what, sizeof(what), "pixel %d,%d", x, y);
            EXPECT_EQ(what, px[y * 16 + x], x < 8 ? 0xff00ff00u : 0xffff0000u);
        }

    /* Identifiers. */
    VkShaderModule mods[2];
    uint32_t *code[2];
    size_t size[2];
    static const char *const names[2] = { "clearatt_vert.spv", "clearatt_frag.spv" };
    for (int i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        FILE *f = fopen(path, "rb");
        if (!f) { perror(path); return 2; }
        fseek(f, 0, SEEK_END);
        size[i] = ftell(f);
        fseek(f, 0, SEEK_SET);
        code[i] = malloc(size[i]);
        if (fread(code[i], 1, size[i], f) != size[i]) { perror(path); return 2; }
        fclose(f);
        mods[i] = vkctx_shader(&c, path);
    }
    VkShaderModuleIdentifierEXT id[3] = { { VK_STRUCTURE_TYPE_SHADER_MODULE_IDENTIFIER_EXT }, { VK_STRUCTURE_TYPE_SHADER_MODULE_IDENTIFIER_EXT },
                                          { VK_STRUCTURE_TYPE_SHADER_MODULE_IDENTIFIER_EXT } };
    getIdent(c.device, mods[0], &id[0]);
    VkShaderModuleCreateInfo smci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, size[0], code[0] };
    getInfoIdent(c.device, &smci, &id[1]);
    getIdent(c.device, mods[1], &id[2]);
    EXPECT_EQ("identifier size", id[0].identifierSize > 0 && id[0].identifierSize <= VK_MAX_SHADER_MODULE_IDENTIFIER_SIZE_EXT, 1);
    EXPECT_EQ("module and create info identifiers equal",
              id[0].identifierSize == id[1].identifierSize && !memcmp(id[0].identifier, id[1].identifier, id[0].identifierSize), 1);
    EXPECT_EQ("different modules' identifiers differ", !memcmp(id[0].identifier, id[2].identifier, id[0].identifierSize), 0);

    /* A pipeline from identifiers alone needs compiling. */
    /* The clearatt shaders read a uniform buffer at set 0, binding 0. */
    VkDescriptorSetLayoutBinding binding = { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo sli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &binding };
    VkDescriptorSetLayout sl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &sli, NULL, &sl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &sl, 0, NULL };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkPipelineShaderStageModuleIdentifierCreateInfoEXT sid[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_MODULE_IDENTIFIER_CREATE_INFO_EXT, NULL, id[0].identifierSize, id[0].identifier },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_MODULE_IDENTIFIER_CREATE_INFO_EXT, NULL, id[2].identifierSize, id[2].identifier },
    };
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &sid[0], 0, VK_SHADER_STAGE_VERTEX_BIT, VK_NULL_HANDLE, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &sid[1], 0, VK_SHADER_STAGE_FRAGMENT_BIT, VK_NULL_HANDLE, "main", NULL },
    };
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState cba = { 0 };
    cba.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &cba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    VkPipelineRenderingCreateInfo pri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &format };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &pri, VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT,
                                         2, stages, &vi, &ia, NULL, &vp, &rs, &ms, NULL, &blend, &dy, pl };
    VkPipeline pipe = (VkPipeline)(uintptr_t)1;
    VkResult r = vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe);
    EXPECT_EQ("pipeline from identifiers", r, VK_PIPELINE_COMPILE_REQUIRED);
    EXPECT_EQ("pipeline from identifiers is null", (uintptr_t)pipe, 0);

    /* With modules, the same pipeline compiles. */
    stages[0].pNext = stages[1].pNext = NULL;
    stages[0].module = mods[0];
    stages[1].module = mods[1];
    gpi.flags = 0;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipe));
    vkDestroyPipeline(c.device, pipe, NULL);

    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
