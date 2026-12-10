/* GPU test: VK_KHR_maintenance10, VK_KHR_maintenance11 and VK_KHR_maintenance12.
 *   - the features, properties, depth/stencil copy format features and queue family transfer granularity
 *   - a device made with NULL pQueuePriorities (maintenance12)
 *   - sRGB vertex attributes decode to linear (maintenance10), in a plain pipeline and through a geometry shader,
 *     whose vertex stage fetches attributes itself (with an R8G8_SNORM attribute alongside, for its normalization)
 *   - vkCmdResolveImage2 of depth/stencil images with VkResolveImageModeInfoKHR (maintenance10): SAMPLE_ZERO, MIN and MAX
 *     depth, single-aspect resolves that keep the other aspect (maintenance12), a region that is part of the image,
 *     and a depth-only format
 *   - VK_IMAGE_CREATE_ALIAS_SINGLE_LAYER_DESCRIPTOR_BIT_KHR: a 2D view used as arrayed and a 2D array view used as
 *     not (maintenance11)
 *   - vkCmdEndRendering2KHR */
#include "vkcommon.h"
#include <math.h>

#ifndef VK_KHR_maintenance12
#define VK_KHR_maintenance12 1
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_12_FEATURES_KHR ((VkStructureType)1000680000)
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_12_PROPERTIES_KHR ((VkStructureType)1000680001)
typedef struct VkPhysicalDeviceMaintenance12FeaturesKHR { VkStructureType sType; void *pNext; VkBool32 maintenance12; } VkPhysicalDeviceMaintenance12FeaturesKHR;
typedef struct VkPhysicalDeviceMaintenance12PropertiesKHR { VkStructureType sType; void *pNext; uint32_t maxInputAttachmentIndex; } VkPhysicalDeviceMaintenance12PropertiesKHR;
#endif

static struct vkctx c;
static const char *dir;

static VkShaderModule shader(const char *name)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return vkctx_shader(&c, path);
}

static int has_extension(const char *name)
{
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(c.physical, NULL, &n, NULL);
    VkExtensionProperties *e = calloc(n, sizeof(*e));
    vkEnumerateDeviceExtensionProperties(c.physical, NULL, &n, e);
    int found = 0;
    for (uint32_t i = 0; i < n; i++)
        found |= strcmp(e[i].extensionName, name) == 0;
    free(e);
    return found;
}

/* The device: maintenance10, 11 and 12, the geometry shader, and pQueuePriorities NULL. */
static void init(void)
{
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "mvktest", 1, "mvktest", 1, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL };
    CHECK(vkCreateInstance(&ici, NULL, &c.instance));
    uint32_t n = 1;
    CHECK(vkEnumeratePhysicalDevices(c.instance, &n, &c.physical));
    vkGetPhysicalDeviceMemoryProperties(c.physical, &c.memory);

    VkPhysicalDeviceMaintenance12FeaturesKHR m12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_12_FEATURES_KHR };
    VkPhysicalDeviceMaintenance11FeaturesKHR m11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_11_FEATURES_KHR, &m12 };
    VkPhysicalDeviceMaintenance10FeaturesKHR m10 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_10_FEATURES_KHR, &m11 };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &m10 };
    vkGetPhysicalDeviceFeatures2(c.physical, &f2);
    printf("features: maintenance10 %u, maintenance11 %u, maintenance12 %u\n", m10.maintenance10, m11.maintenance11, m12.maintenance12);
    EXPECT_EQ("maintenance10", m10.maintenance10, 1);
    EXPECT_EQ("maintenance11", m11.maintenance11, 1);
    EXPECT_EQ("maintenance12", m12.maintenance12, 1);
    EXPECT_EQ("geometryShader", f2.features.geometryShader, 1);
    VkPhysicalDeviceFeatures2 want = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &m10 };
    want.features.geometryShader = VK_TRUE;
    m12.pNext = NULL;

    c.queue_family = 0;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_maintenance10", "VK_KHR_maintenance11", "VK_KHR_maintenance12" };
    for (unsigned i = 1; i < 4; i++)
        EXPECT_EQ(de[i], has_extension(de[i]), 1);
    /* With maintenance12, pQueuePriorities may be NULL. */
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, c.queue_family, 1, NULL };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &want, 0, 1, &qci, 0, NULL, 4, de, NULL };
    CHECK(vkCreateDevice(c.physical, &dci, NULL, &c.device));
    vkGetDeviceQueue(c.device, c.queue_family, 0, &c.queue);
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, c.queue_family };
    CHECK(vkCreateCommandPool(c.device, &pci, NULL, &c.pool));
}

static void check_properties(void)
{
    VkPhysicalDeviceMaintenance12PropertiesKHR p12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_12_PROPERTIES_KHR };
    VkPhysicalDeviceMaintenance10PropertiesKHR p10 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_10_PROPERTIES_KHR, &p12 };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p10 };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    printf("properties: rgba4OpaqueBlackSwizzled %u, resolveSrgbFormatAppliesTransferFunction %u, "
           "resolveSrgbFormatSupportsTransferFunctionControl %u, maxInputAttachmentIndex %u\n",
           p10.rgba4OpaqueBlackSwizzled, p10.resolveSrgbFormatAppliesTransferFunction,
           p10.resolveSrgbFormatSupportsTransferFunctionControl, p12.maxInputAttachmentIndex);
    EXPECT_EQ("resolveSrgbFormatAppliesTransferFunction", p10.resolveSrgbFormatAppliesTransferFunction, 1);
    EXPECT_EQ("maxInputAttachmentIndex >= maxPerStageDescriptorInputAttachments",
              p12.maxInputAttachmentIndex >= p2.properties.limits.maxPerStageDescriptorInputAttachments, 1);

    VkFormatProperties3 f3 = { VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3 };
    VkFormatProperties2 fp2 = { VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2, &f3 };
    vkGetPhysicalDeviceFormatProperties2(c.physical, VK_FORMAT_D32_SFLOAT_S8_UINT, &fp2);
    VkFormatFeatureFlags2 copy_bits = VK_FORMAT_FEATURE_2_DEPTH_COPY_ON_COMPUTE_QUEUE_BIT_KHR | VK_FORMAT_FEATURE_2_DEPTH_COPY_ON_TRANSFER_QUEUE_BIT_KHR |
                                      VK_FORMAT_FEATURE_2_STENCIL_COPY_ON_COMPUTE_QUEUE_BIT_KHR | VK_FORMAT_FEATURE_2_STENCIL_COPY_ON_TRANSFER_QUEUE_BIT_KHR;
    EXPECT_EQ("D32_SFLOAT_S8_UINT depth and stencil copy on compute and transfer queues", f3.optimalTilingFeatures & copy_bits, copy_bits);
    vkGetPhysicalDeviceFormatProperties2(c.physical, VK_FORMAT_R8G8B8A8_SRGB, &fp2);
    EXPECT_EQ("R8G8B8A8_SRGB copies no depth or stencil", f3.optimalTilingFeatures & copy_bits, 0);
    EXPECT_EQ("R8G8B8A8_SRGB vertex buffer", (f3.bufferFeatures & VK_FORMAT_FEATURE_2_VERTEX_BUFFER_BIT) != 0, 1);

    uint32_t n = 0;
    vkGetPhysicalDeviceQueueFamilyProperties2(c.physical, &n, NULL);
    VkQueueFamilyOptimalImageTransferGranularityPropertiesKHR g[8];
    VkQueueFamilyProperties2 q[8];
    if (n > 8) n = 8;
    for (uint32_t i = 0; i < n; i++)
    {
        g[i] = (VkQueueFamilyOptimalImageTransferGranularityPropertiesKHR){ VK_STRUCTURE_TYPE_QUEUE_FAMILY_OPTIMAL_IMAGE_TRANSFER_GRANULARITY_PROPERTIES_KHR };
        q[i] = (VkQueueFamilyProperties2){ VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, &g[i] };
    }
    vkGetPhysicalDeviceQueueFamilyProperties2(c.physical, &n, q);
    for (uint32_t i = 0; i < n; i++)
    {
        VkExtent3D e = g[i].optimalImageTransferGranularity;
        EXPECT_EQ("optimalImageTransferGranularity is (1,1,1)", e.width == 1 && e.height == 1 && e.depth == 1, 1);
        VkExtent3D m = q[i].queueFamilyProperties.minImageTransferGranularity;
        EXPECT_EQ("minImageTransferGranularity is (1,1,1)", m.width == 1 && m.height == 1 && m.depth == 1, 1);
    }
    printf("queue families: %u, optimal and minimum image transfer granularity (1,1,1)\n", n);
}

static struct vkimg image(VkFormat format, uint32_t w, uint32_t h, uint32_t layers, VkSampleCountFlagBits samples,
                          VkImageCreateFlags flags, VkImageUsageFlags usage, VkImageViewType view_type, VkImageAspectFlags aspect)
{
    struct vkimg i = { 0 };
    i.format = format; i.width = w; i.height = h;
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, flags, VK_IMAGE_TYPE_2D, format, { w, h, 1 }, 1, layers,
                              samples, VK_IMAGE_TILING_OPTIMAL, usage, VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED };
    CHECK(vkCreateImage(c.device, &ici, NULL, &i.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(c.device, i.image, &req);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size,
                                 vkctx_memory_type(&c, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    CHECK(vkAllocateMemory(c.device, &mai, NULL, &i.memory));
    CHECK(vkBindImageMemory(c.device, i.image, i.memory, 0));
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, i.image, view_type, format, { 0 }, { aspect, 0, 1, 0, 1 } };
    CHECK(vkCreateImageView(c.device, &vci, NULL, &i.view));
    return i;
}

static void barrier(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT,
                               VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, from, to,
                               VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, img, { aspect, 0, 1, 0, 1 } };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

/* ---- sRGB vertex attributes ---- */

static float srgb_to_linear(float c)
{
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static VkPipeline srgb_pipeline(VkPipelineLayout layout, VkShaderModule vs, VkShaderModule gs, VkShaderModule fs)
{
    VkPipelineShaderStageCreateInfo stages[3] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_GEOMETRY_BIT, gs, "main", NULL },
    };
    /* Per instance: location 0 is R8G8B8A8_SRGB, location 1 R8_SRGB and location 2 R8G8_SNORM, both read as a vec4. */
    VkVertexInputBindingDescription vb[3] = { { 0, 4, VK_VERTEX_INPUT_RATE_INSTANCE }, { 1, 1, VK_VERTEX_INPUT_RATE_INSTANCE },
                                              { 2, 2, VK_VERTEX_INPUT_RATE_INSTANCE } };
    VkVertexInputAttributeDescription va[3] = { { 0, 0, VK_FORMAT_R8G8B8A8_SRGB, 0 }, { 1, 1, VK_FORMAT_R8_SRGB, 0 }, { 2, 2, VK_FORMAT_R8G8_SNORM, 0 } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, NULL, 0, 3, vb, 3, va };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkPipelineColorBlendAttachmentState ba[3] = { { 0 }, { 0 }, { 0 } };
    ba[0].colorWriteMask = ba[1].colorWriteMask = ba[2].colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 3, ba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    VkFormat formats[3] = { VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 3, formats };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, gs ? 3 : 2, stages, &vi, &ia, NULL, &vp, &rs, &ms, &ds,
                                         &blend, &dy, layout };
    VkPipeline p;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &p));
    return p;
}

static void test_srgb_vertex(int geometry)
{
    PFN_vkCmdEndRendering2KHR end_rendering2 = (PFN_vkCmdEndRendering2KHR)vkGetDeviceProcAddr(c.device, "vkCmdEndRendering2KHR");
    EXPECT_EQ("vkCmdEndRendering2KHR", end_rendering2 != NULL, 1);
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkPipeline p = srgb_pipeline(pl, shader("maintenance_srgb_vert.spv"), geometry ? shader("maintenance_srgb_geom.spv") : VK_NULL_HANDLE,
                                 shader("maintenance_srgb_frag.spv"));

    static const uint8_t rgba[4][4] = { { 0, 10, 11, 255 }, { 64, 128, 188, 0 }, { 255, 1, 200, 128 }, { 50, 100, 150, 77 } };
    static const uint8_t r[4] = { 3, 128, 240, 255 };
    static const int8_t sn[4][2] = { { -128, -127 }, { 0, 127 }, { 64, -64 }, { 1, -1 } };
    struct vkbuf vb0 = vkctx_buffer(&c, sizeof(rgba), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    struct vkbuf vb1 = vkctx_buffer(&c, sizeof(r), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    struct vkbuf vb2 = vkctx_buffer(&c, sizeof(sn), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    memcpy(vb0.map, rgba, sizeof(rgba));
    memcpy(vb1.map, r, sizeof(r));
    memcpy(vb2.map, sn, sizeof(sn));
    struct vkimg t0 = vkctx_image(&c, VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    struct vkimg t1 = vkctx_image(&c, VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    struct vkimg t2 = vkctx_image(&c, VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    struct vkimg *targets[3] = { &t0, &t1, &t2 };

    VkCommandBuffer cb = vkctx_begin(&c);
    VkRenderingAttachmentInfo att[3];
    for (int i = 0; i < 3; i++)
    {
        vkctx_barrier(cb, targets[i]->image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        att[i] = (VkRenderingAttachmentInfo){ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, targets[i]->view, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        att[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; att[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att[i].clearValue.color.float32[0] = -1.0f;
    }
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, { { 0, 0 }, { 4, 1 } }, 1, 0, 3, att };
    vkCmdBeginRendering(cb, &ri);
    VkViewport v = { 0, 0, 4, 1, 0, 1 };
    VkRect2D s = { { 0, 0 }, { 4, 1 } };
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &s);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    VkBuffer bufs[3] = { vb0.buffer, vb1.buffer, vb2.buffer };
    VkDeviceSize offs[3] = { 0, 0, 0 };
    vkCmdBindVertexBuffers(cb, 0, 3, bufs, offs);
    vkCmdDraw(cb, 3, 4, 0, 0);
    VkRenderingEndInfoKHR end = { VK_STRUCTURE_TYPE_RENDERING_END_INFO_KHR };
    end_rendering2(cb, &end);
    struct vkbuf rb[3];
    for (int i = 0; i < 3; i++)
    {
        vkctx_barrier(cb, targets[i]->image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        rb[i] = vkctx_readback(&c, cb, targets[i], 16);
    }
    vkctx_submit(&c, cb);

    const float *o0 = rb[0].map, *o1 = rb[1].map, *o2 = rb[2].map;
    int bad = 0;
    for (int i = 0; i < 4; i++)
    {
        float want0[4] = { srgb_to_linear(rgba[i][0] / 255.0f), srgb_to_linear(rgba[i][1] / 255.0f), srgb_to_linear(rgba[i][2] / 255.0f), rgba[i][3] / 255.0f };
        float want1[4] = { srgb_to_linear(r[i] / 255.0f), 0.0f, 0.0f, 1.0f };
        float want2[4] = { fmaxf(sn[i][0] / 127.0f, -1.0f), fmaxf(sn[i][1] / 127.0f, -1.0f), 0.0f, 1.0f };
        for (int k = 0; k < 4; k++)
        {
            if (fabsf(o2[i * 4 + k] - want2[k]) > 1e-6f && bad++ < 8)
                printf("FAIL %s instance %d component %d: R8G8_SNORM got %f want %f\n", geometry ? "geometry" : "plain", i, k,
                       o2[i * 4 + k], want2[k]);
            if (fabsf(o0[i * 4 + k] - want0[k]) > 2e-4f || fabsf(o1[i * 4 + k] - want1[k]) > 2e-4f)
            {
                if (bad++ < 8)
                    printf("FAIL %s instance %d component %d: R8G8B8A8_SRGB got %f want %f, R8_SRGB got %f want %f\n",
                           geometry ? "geometry" : "plain", i, k, o0[i * 4 + k], want0[k], o1[i * 4 + k], want1[k]);
            }
        }
    }
    failures += bad;
    printf("sRGB vertex attributes, %s pipeline: %s (instance 1: %.4f %.4f %.4f %.4f)\n", geometry ? "geometry shader" : "plain",
           bad ? "FAIL" : "decoded", o0[4], o0[5], o0[6], o0[7]);
}

/* ---- depth/stencil resolve ---- */

#define DW 8
#define DH 8

static VkPipeline ds_pipeline(VkPipelineLayout layout, VkShaderModule vs, VkShaderModule fs, VkFormat format, VkSampleMask mask)
{
    VkPipelineShaderStageCreateInfo stage[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", NULL },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_4_BIT, VK_FALSE, 0, &mask };
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = VK_TRUE; ds.depthWriteEnable = VK_TRUE; ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    ds.stencilTestEnable = format == VK_FORMAT_D32_SFLOAT_S8_UINT;
    ds.front = (VkStencilOpState){ VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_COMPARE_OP_ALWAYS, 0xff, 0xff, 0 };
    ds.back = ds.front;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    VkDynamicState dyn[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_STENCIL_REFERENCE };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 3, dyn };
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 0, NULL, format,
                                         format == VK_FORMAT_D32_SFLOAT_S8_UINT ? format : VK_FORMAT_UNDEFINED };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stage, &vi, &ia, NULL, &vp, &rs, &ms, &ds,
                                         &blend, &dy, layout };
    VkPipeline p;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &p));
    return p;
}

struct ds_case {
    const char *name;
    VkImageAspectFlags aspects;
    VkResolveModeFlagBits depth_mode, stencil_mode;
    int partial;
    float want_depth;     /* inside the region */
    unsigned want_stencil;
};

/* The multisample image holds, in every pixel, sample 0 at depth 0.5 and stencil 5, sample 1 at 0.25 and 9, and
 * samples 2 and 3 at 0.75 and 200. The destination starts at depth 1.0 and stencil 0x33. */
static void test_ds_resolve(VkFormat format)
{
    int has_stencil = format == VK_FORMAT_D32_SFLOAT_S8_UINT;
    VkImageAspectFlags all = VK_IMAGE_ASPECT_DEPTH_BIT | (has_stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 12 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 0, NULL, 1, &pcr };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkShaderModule vs = shader("depthbounds_vert.spv");
    VkShaderModule fs = shader("maintenance_empty_frag.spv");
    struct { VkSampleMask mask; float z; uint32_t stencil; } passes[3] = { { 0x1, 0.5f, 5 }, { 0x2, 0.25f, 9 }, { 0xc, 0.75f, 200 } };
    VkPipeline pipes[3];
    for (int i = 0; i < 3; i++)
        pipes[i] = ds_pipeline(pl, vs, fs, format, passes[i].mask);

    struct vkimg msimg = image(format, DW, DH, 1, VK_SAMPLE_COUNT_4_BIT, 0, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                               VK_IMAGE_VIEW_TYPE_2D, all);
    struct vkimg dst = image(format, DW, DH, 1, VK_SAMPLE_COUNT_1_BIT, 0,
                             VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                             VK_IMAGE_VIEW_TYPE_2D, all);

    VkCommandBuffer cb = vkctx_begin(&c);
    barrier(cb, msimg.image, all, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo att = { VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, NULL, msimg.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.clearValue.depthStencil.depth = 1.0f;
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, { { 0, 0 }, { DW, DH } }, 1, 0, 0, NULL, &att, has_stencil ? &att : NULL };
    vkCmdBeginRendering(cb, &ri);
    VkViewport v = { 0, 0, DW, DH, 0, 1 };
    VkRect2D s = { { 0, 0 }, { DW, DH } };
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &s);
    for (int i = 0; i < 3; i++)
    {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes[i]);
        vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, passes[i].stencil);
        float pc[3] = { -1.0f, 1.0f, passes[i].z };
        vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), pc);
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    vkCmdEndRendering(cb);
    barrier(cb, msimg.image, all, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vkctx_submit(&c, cb);

    struct ds_case cases[] = {
        { "both, depth MIN, stencil SAMPLE_ZERO", all, VK_RESOLVE_MODE_MIN_BIT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 0.25f, 5 },
        { "both, depth SAMPLE_ZERO", all, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 0.5f, 5 },
        { "depth only, MAX", VK_IMAGE_ASPECT_DEPTH_BIT, VK_RESOLVE_MODE_MAX_BIT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 0.75f, 0x33 },
        { "stencil only, SAMPLE_ZERO", VK_IMAGE_ASPECT_STENCIL_BIT, VK_RESOLVE_MODE_NONE, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 0, 1.0f, 5 },
        { "both, part of the image, depth MAX", all, VK_RESOLVE_MODE_MAX_BIT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 1, 0.75f, 5 },
        { "depth only, part of the image, MIN", VK_IMAGE_ASPECT_DEPTH_BIT, VK_RESOLVE_MODE_MIN_BIT, VK_RESOLVE_MODE_SAMPLE_ZERO_BIT, 1, 0.25f, 0x33 },
    };
    for (unsigned k = 0; k < sizeof(cases) / sizeof(cases[0]); k++)
    {
        struct ds_case *dc = &cases[k];
        if (!has_stencil && (dc->aspects & VK_IMAGE_ASPECT_STENCIL_BIT) && !(dc->aspects & VK_IMAGE_ASPECT_DEPTH_BIT))
            continue;
        cb = vkctx_begin(&c);
        barrier(cb, dst.image, all, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkClearDepthStencilValue clear = { 1.0f, 0x33 };
        VkImageSubresourceRange range = { all, 0, 1, 0, 1 };
        vkCmdClearDepthStencilImage(cb, dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
        barrier(cb, dst.image, all, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

        VkImageAspectFlags aspects = dc->aspects & all;
        /* The partial region: 4x3 source texels at (2,1) to the destination at (3,4). */
        VkImageResolve2 region = { VK_STRUCTURE_TYPE_IMAGE_RESOLVE_2, NULL, { aspects, 0, 0, 1 }, { 0, 0, 0 }, { aspects, 0, 0, 1 }, { 0, 0, 0 },
                                   { DW, DH, 1 } };
        if (dc->partial)
        {
            region.srcOffset = (VkOffset3D){ 2, 1, 0 };
            region.dstOffset = (VkOffset3D){ 3, 4, 0 };
            region.extent = (VkExtent3D){ 4, 3, 1 };
        }
        VkResolveImageModeInfoKHR mode = { VK_STRUCTURE_TYPE_RESOLVE_IMAGE_MODE_INFO_KHR, NULL, 0,
                                           (aspects & VK_IMAGE_ASPECT_DEPTH_BIT) ? dc->depth_mode : VK_RESOLVE_MODE_NONE,
                                           (aspects & VK_IMAGE_ASPECT_STENCIL_BIT) ? dc->stencil_mode : VK_RESOLVE_MODE_NONE };
        VkResolveImageInfo2 rii = { VK_STRUCTURE_TYPE_RESOLVE_IMAGE_INFO_2, &mode, msimg.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                    dst.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region };
        vkCmdResolveImage2(cb, &rii);

        barrier(cb, dst.image, all, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        struct vkbuf db = vkctx_buffer(&c, DW * DH * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        struct vkbuf sb = vkctx_buffer(&c, DW * DH, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        VkBufferImageCopy dr = { 0, 0, 0, { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 }, { 0, 0, 0 }, { DW, DH, 1 } };
        vkCmdCopyImageToBuffer(cb, dst.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, db.buffer, 1, &dr);
        if (has_stencil)
        {
            VkBufferImageCopy sr = { 0, 0, 0, { VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1 }, { 0, 0, 0 }, { DW, DH, 1 } };
            vkCmdCopyImageToBuffer(cb, dst.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sb.buffer, 1, &sr);
        }
        vkctx_submit(&c, cb);

        const float *d = db.map;
        const uint8_t *st = sb.map;
        int bad = 0;
        for (int y = 0; y < DH; y++)
            for (int x = 0; x < DW; x++)
            {
                int inside = !dc->partial || (x >= 3 && x < 7 && y >= 4 && y < 7);
                float want_d = inside && (aspects & VK_IMAGE_ASPECT_DEPTH_BIT) ? dc->want_depth : 1.0f;
                unsigned want_s = inside && (aspects & VK_IMAGE_ASPECT_STENCIL_BIT) ? dc->want_stencil : 0x33;
                if (fabsf(d[y * DW + x] - want_d) > 1e-6f || (has_stencil && st[y * DW + x] != want_s))
                {
                    if (bad++ < 4)
                        printf("FAIL %s %s at (%d,%d): depth %f stencil %u, want %f %u\n", format == VK_FORMAT_D32_SFLOAT ? "D32" : "D32S8",
                               dc->name, x, y, d[y * DW + x], has_stencil ? st[y * DW + x] : 0, want_d, want_s);
                }
            }
        failures += bad;
        printf("resolve %-5s %-40s %s\n", has_stencil ? "D32S8" : "D32", dc->name, bad ? "FAIL" : "ok");
    }
}

/* ---- single-layer descriptor aliasing ---- */

static void test_alias(void)
{
    VkImageUsageFlags use = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    VkImageCreateFlags alias = VK_IMAGE_CREATE_ALIAS_SINGLE_LAYER_DESCRIPTOR_BIT_KHR;
    struct vkimg a = image(VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, 1, VK_SAMPLE_COUNT_1_BIT, alias, use, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT);
    struct vkimg b = image(VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, 1, VK_SAMPLE_COUNT_1_BIT, alias, use, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_COLOR_BIT);
    struct vkimg sa = image(VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, 1, VK_SAMPLE_COUNT_1_BIT, alias, use, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT);
    struct vkimg sb = image(VK_FORMAT_R32G32B32A32_SFLOAT, 4, 1, 1, VK_SAMPLE_COUNT_1_BIT, alias, use, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_ASPECT_COLOR_BIT);
    struct vkbuf out = vkctx_buffer(&c, 16 * 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(out.map, 0xff, out.size);

    static const float texels[4][4][4] = {
        { { 0.1f, 0.2f, 0.3f, 0.4f }, { 0.5f, 0.6f, 0.7f, 0.8f }, { 0.9f, 1.0f, 0.0f, 0.25f }, { 0.75f, 0.5f, 0.25f, 1.0f } },
        { { 1.1f, 1.2f, 1.3f, 1.4f }, { 1.5f, 1.6f, 1.7f, 1.8f }, { 1.9f, 2.0f, 1.0f, 1.25f }, { 1.75f, 1.5f, 1.25f, 2.0f } },
        { { 2.1f, 2.2f, 2.3f, 2.4f }, { 2.5f, 2.6f, 2.7f, 2.8f }, { 2.9f, 3.0f, 2.0f, 2.25f }, { 2.75f, 2.5f, 2.25f, 3.0f } },
        { { 3.1f, 3.2f, 3.3f, 3.4f }, { 3.5f, 3.6f, 3.7f, 3.8f }, { 3.9f, 4.0f, 3.0f, 3.25f }, { 3.75f, 3.5f, 3.25f, 4.0f } },
    };
    struct vkbuf up = vkctx_buffer(&c, sizeof(texels), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    memcpy(up.map, texels, sizeof(texels));
    struct vkimg *imgs[4] = { &a, &b, &sa, &sb };

    VkDescriptorSetLayoutBinding bind[5] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 5, bind };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
                                        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                          shader("maintenance_alias_comp.spv"), "main", NULL }, pl };
    VkPipeline p;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &p));
    VkDescriptorPoolSize sizes[3] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 },
                                      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 3, sizes };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dai, &set));
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler smp;
    CHECK(vkCreateSampler(c.device, &sci, NULL, &smp));
    VkDescriptorImageInfo ii[4] = { { smp, a.view, VK_IMAGE_LAYOUT_GENERAL }, { smp, b.view, VK_IMAGE_LAYOUT_GENERAL },
                                    { VK_NULL_HANDLE, sa.view, VK_IMAGE_LAYOUT_GENERAL }, { VK_NULL_HANDLE, sb.view, VK_IMAGE_LAYOUT_GENERAL } };
    VkDescriptorBufferInfo bi = { out.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w[5];
    for (int i = 0; i < 5; i++)
    {
        w[i] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, (uint32_t)i, 0, 1, bind[i].descriptorType };
        if (i < 4) w[i].pImageInfo = &ii[i]; else w[i].pBufferInfo = &bi;
    }
    vkUpdateDescriptorSets(c.device, 5, w, 0, NULL);

    VkCommandBuffer cb = vkctx_begin(&c);
    for (int i = 0; i < 4; i++)
    {
        barrier(cb, imgs[i]->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy r = { (VkDeviceSize)i * 64, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { 4, 1, 1 } };
        vkCmdCopyBufferToImage(cb, up.buffer, imgs[i]->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        barrier(cb, imgs[i]->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
    vkCmdDispatch(cb, 1, 1, 1);
    barrier(cb, sa.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    barrier(cb, sb.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf ra = vkctx_readback(&c, cb, &sa, 16);
    struct vkbuf rbb = vkctx_readback(&c, cb, &sb, 16);
    vkctx_submit(&c, cb);

    const float *o = out.map;
    int bad = 0;
    static const char *what[4] = { "2D view sampled as arrayed", "2D array view sampled as 2D", "2D view loaded as arrayed",
                                   "2D array view loaded as 2D" };
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++)
                if (o[(k * 4 + i) * 4 + j] != texels[k][i][j])
                {
                    if (bad++ < 6)
                        printf("FAIL %s texel %d component %d: got %f want %f\n", what[k], i, j, o[(k * 4 + i) * 4 + j], texels[k][i][j]);
                }
    const float *wa = ra.map, *wb = rbb.map;
    for (int i = 0; i < 4; i++)
    {
        float want_a[4] = { i * 0.25f, 0.5f, 0.75f, 1.0f }, want_b[4] = { 1.0f, i * 0.125f, 0.0f, 0.5f };
        for (int j = 0; j < 4; j++)
            if (wa[i * 4 + j] != want_a[j] || wb[i * 4 + j] != want_b[j])
            {
                if (bad++ < 10)
                    printf("FAIL stored texel %d component %d: 2D view as arrayed %f want %f, 2D array view as 2D %f want %f\n",
                           i, j, wa[i * 4 + j], want_a[j], wb[i * 4 + j], want_b[j]);
            }
    }
    failures += bad;
    printf("single-layer descriptor aliasing: %s\n", bad ? "FAIL" : "sampled, loaded and stored both ways");
}

int main(int argc, char **argv)
{
    dir = argc > 1 ? argv[1] : ".";
    init();
    check_properties();
    test_srgb_vertex(0);
    test_srgb_vertex(1);
    test_ds_resolve(VK_FORMAT_D32_SFLOAT_S8_UINT);
    test_ds_resolve(VK_FORMAT_D32_SFLOAT);
    test_alias();
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
