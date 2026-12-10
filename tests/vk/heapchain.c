/* GPU test: untyped access chains made inside helper functions, to resources that VK_EXT_descriptor_heap set/binding
 * mappings put in the resource heap (heapchain.spvasm). Helpers are emitted before the entry point, so they get the
 * descriptors' addresses as arguments. */
#include "vkcommon.h"

#define HEAP_USAGE (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | \
                    VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT)

static VkDeviceAddress address_of(struct vkctx *c, struct vkbuf *b)
{
    VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b->buffer };
    return vkGetBufferDeviceAddress(c->device, &info);
}

static VkDescriptorSetAndBindingMappingEXT mapping(uint32_t binding, VkSpirvResourceTypeFlagsEXT mask, VkDescriptorMappingSourceEXT source)
{
    VkDescriptorSetAndBindingMappingEXT m = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT };
    m.descriptorSet = 0;
    m.firstBinding = binding;
    m.bindingCount = 1;
    m.resourceMask = mask;
    m.source = source;
    return m;
}

int main(int argc, char **argv)
{
    char spv[1024];
    snprintf(spv, sizeof(spv), "%s/heapchain_spvasm.spv", argc > 1 ? argv[1] : ".");
    struct vkctx c;
    VkPhysicalDeviceDescriptorHeapFeaturesEXT heapf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT };
    VkPhysicalDeviceShaderUntypedPointersFeaturesKHR untyped = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_UNTYPED_POINTERS_FEATURES_KHR, &heapf };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &untyped };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13 };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    heapf.descriptorHeap = VK_TRUE;
    untyped.shaderUntypedPointers = VK_TRUE;
    v12.bufferDeviceAddress = VK_TRUE;
    v13.synchronization2 = VK_TRUE;
    v13.maintenance4 = VK_TRUE;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_EXT_descriptor_heap", "VK_KHR_shader_untyped_pointers",
                                      "VK_KHR_maintenance5" };
    vkctx_init(&c, &f2, de, 4);

#define GET(name) PFN_##name name = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)
    GET(vkWriteResourceDescriptorsEXT);
    GET(vkCmdBindResourceHeapEXT);
    GET(vkCmdPushDataEXT);
    if (!vkWriteResourceDescriptorsEXT || !vkCmdBindResourceHeapEXT || !vkCmdPushDataEXT)
    {
        printf("FAIL: missing entry points\n");
        return 1;
    }

    struct vkbuf resources = vkctx_buffer(&c, 4096, HEAP_USAGE);
    struct vkbuf out = vkctx_buffer(&c, 256, HEAP_USAGE);
    memset(resources.map, 0, 4096);
    memset(out.map, 0, 256);
    /* Four texel buffers: tb's holds 7; tba's three hold 100, 200 and 300. */
    static const uint32_t values[4] = { 7, 100, 200, 300 };
    VkTexelBufferDescriptorInfoEXT tbi[4];
    VkResourceDescriptorInfoEXT res[4];
    VkHostAddressRangeEXT dst[4];
    char *rh = resources.map;
    for (uint32_t i = 0; i < 4; i++)
    {
        struct vkbuf t = vkctx_buffer(&c, 256, HEAP_USAGE);
        ((uint32_t *)t.map)[0] = values[i];
        tbi[i] = (VkTexelBufferDescriptorInfoEXT){ VK_STRUCTURE_TYPE_TEXEL_BUFFER_DESCRIPTOR_INFO_EXT, NULL, VK_FORMAT_R32_UINT,
                                                   { address_of(&c, &t), 256 } };
        res[i] = (VkResourceDescriptorInfoEXT){ VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
                                                { .pTexelBuffer = &tbi[i] } };
        /* tb at byte 64; tba's elements from byte 128, 8 bytes apart. */
        dst[i] = (VkHostAddressRangeEXT){ rh + (i == 0 ? 64 : 128 + (i - 1) * 8), 8 };
    }
    CHECK(vkWriteResourceDescriptorsEXT(c.device, 4, res, dst));

    VkDescriptorSetAndBindingMappingEXT maps[3];
    maps[0] = mapping(0, VK_SPIRV_RESOURCE_TYPE_SAMPLED_IMAGE_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT);
    maps[0].sourceData.constantOffset.heapOffset = 64;
    maps[1] = mapping(1, VK_SPIRV_RESOURCE_TYPE_SAMPLED_IMAGE_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT);
    maps[1].sourceData.constantOffset.heapOffset = 128;
    maps[1].sourceData.constantOffset.heapArrayStride = 8;
    maps[2] = mapping(2, VK_SPIRV_RESOURCE_TYPE_READ_WRITE_STORAGE_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT);
    maps[2].sourceData.pushAddressOffset = 0;
    VkShaderDescriptorSetAndBindingMappingInfoEXT mi = { VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT, NULL, 3, maps };
    VkPipelineCreateFlags2CreateInfo flags = { VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO, NULL, VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT };
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, &flags };
    cpi.stage = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &mi, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                                   vkctx_shader(&c, spv), "main", NULL };
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));

    VkCommandBuffer cb = vkctx_begin(&c);
    VkBindHeapInfoEXT rbind = { VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT, NULL, { address_of(&c, &resources), 4096 }, 0, 0 };
    vkCmdBindResourceHeapEXT(cb, &rbind);
    VkDeviceAddress outAddr = address_of(&c, &out);
    VkPushDataInfoEXT pdi = { VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT, NULL, 0, { &outAddr, sizeof(outAddr) } };
    vkCmdPushDataEXT(cb, &pdi);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdDispatch(cb, 1, 1, 1);
    vkctx_submit(&c, cb);

    const uint32_t *o = out.map;
    EXPECT_EQ("texel buffer, chain in a helper", o[0], 7);
    EXPECT_EQ("array element 1, chain in a helper", o[1], 200);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
