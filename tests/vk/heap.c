/* GPU test: VK_EXT_descriptor_heap. A compute shader reads buffers, images, samplers and a texel buffer whose
 * descriptors are in resource and sampler heaps, and uniform data and an address from push data, by each mapping
 * source but the shader record ones. The texel buffer's descriptor is written from a buffer that is destroyed before
 * the dispatch, while another buffer bound to the same memory keeps its address valid. */
#include "vkcommon.h"
#include <math.h>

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
    const char *spv = argc > 1 ? argv[1] : "heap_comp.spv";
    struct vkctx c;
    VkPhysicalDeviceDescriptorHeapFeaturesEXT heapf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT };
    VkPhysicalDeviceShaderUntypedPointersFeaturesKHR untyped = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_UNTYPED_POINTERS_FEATURES_KHR, &heapf };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &untyped };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13 };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };

    VkPhysicalDeviceDescriptorHeapPropertiesEXT props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_PROPERTIES_EXT };
    {
        VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "mvktest", 1, "mvktest", 1, VK_API_VERSION_1_3 };
        VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app };
        VkInstance inst;
        CHECK(vkCreateInstance(&ici, NULL, &inst));
        uint32_t n = 1;
        VkPhysicalDevice pd;
        CHECK(vkEnumeratePhysicalDevices(inst, &n, &pd));
        VkPhysicalDeviceDescriptorHeapFeaturesEXT q = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT };
        VkPhysicalDeviceFeatures2 qf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q };
        vkGetPhysicalDeviceFeatures2(pd, &qf);
        EXPECT_EQ("descriptorHeap", q.descriptorHeap, VK_TRUE);
        VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &props };
        vkGetPhysicalDeviceProperties2(pd, &p2);
        vkDestroyInstance(inst, NULL);
        if (failures)
        {
            printf("FAIL (%d failures)\n", failures);
            return 1;
        }
    }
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
    GET(vkWriteSamplerDescriptorsEXT);
    GET(vkCmdBindResourceHeapEXT);
    GET(vkCmdBindSamplerHeapEXT);
    GET(vkCmdPushDataEXT);
    if (!vkWriteResourceDescriptorsEXT || !vkWriteSamplerDescriptorsEXT || !vkCmdBindResourceHeapEXT ||
        !vkCmdBindSamplerHeapEXT || !vkCmdPushDataEXT)
    {
        printf("FAIL: missing entry points\n");
        return 1;
    }
    const uint32_t img = (uint32_t)props.imageDescriptorSize, buf = (uint32_t)props.bufferDescriptorSize,
                   smp = (uint32_t)props.samplerDescriptorSize;

    struct vkbuf resources = vkctx_buffer(&c, 4096, HEAP_USAGE);
    struct vkbuf samplers = vkctx_buffer(&c, 4096, HEAP_USAGE);
    struct vkbuf out = vkctx_buffer(&c, 1024, HEAP_USAGE);
    struct vkbuf in0 = vkctx_buffer(&c, 256, HEAP_USAGE);
    struct vkbuf in1 = vkctx_buffer(&c, 256, HEAP_USAGE);
    struct vkbuf texels = vkctx_buffer(&c, 256, HEAP_USAGE);
    VkBuffer texelAlias;
    {
        VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, 256, HEAP_USAGE, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
        CHECK(vkCreateBuffer(c.device, &bci, NULL, &texelAlias));
        CHECK(vkBindBufferMemory(c.device, texelAlias, texels.memory, 0));
    }
    struct vkbuf indices = vkctx_buffer(&c, 256, HEAP_USAGE);
    memset(resources.map, 0, 4096);
    memset(samplers.map, 0, 4096);
    memset(out.map, 0, 1024);
    for (uint32_t i = 0; i < 64; i++)
    {
        ((float *)in0.map)[i] = (float)i;
        ((float *)in1.map)[i] = 10.0f * i;
        ((float *)texels.map)[i] = 100.0f + i;
    }
    char *rh = resources.map, *sh = samplers.map;
    ((float *)(rh + 1024))[0] = 2.0f; /* the uniform buffer's data, in the resource heap */

    /* Images: a 1x1 green-ish one for tex (resource heap index 3), a red one for tex2 (index 5). */
    struct vkimg green = vkctx_image(&c, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    struct vkimg red = vkctx_image(&c, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkImageViewCreateInfo gv = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, NULL, 0, green.image, VK_IMAGE_VIEW_TYPE_2D,
                                 VK_FORMAT_R8G8B8A8_UNORM, { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkImageViewCreateInfo rv = gv;
    rv.image = red.image;
    VkImageDescriptorInfoEXT gi = { VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT, NULL, &gv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkImageDescriptorInfoEXT ri = { VK_STRUCTURE_TYPE_IMAGE_DESCRIPTOR_INFO_EXT, NULL, &rv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDeviceAddressRangeEXT in0r = { address_of(&c, &in0), 256 }, in1r = { address_of(&c, &in1), 256 };
    VkTexelBufferDescriptorInfoEXT tbi = { VK_STRUCTURE_TYPE_TEXEL_BUFFER_DESCRIPTOR_INFO_EXT, NULL, VK_FORMAT_R32_SFLOAT,
                                           { address_of(&c, &texels), 256 } };
    VkResourceDescriptorInfoEXT res[5] = {
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, { .pImage = &gi } },
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, { .pImage = &ri } },
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, { .pAddressRange = &in0r } },
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, { .pAddressRange = &in1r } },
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, { .pTexelBuffer = &tbi } },
    };
    VkHostAddressRangeEXT resDst[5] = {
        { rh + 3 * img, img }, { rh + 5 * img, img }, { rh + 64, buf }, { rh + 64 + buf, buf }, { rh + 512, img },
    };
    CHECK(vkWriteResourceDescriptorsEXT(c.device, 5, res, resDst));
    /* The texel descriptor stays valid: texelAlias, on the same memory, has its address. */
    {
        VkBufferDeviceAddressInfo ai = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, texelAlias };
        EXPECT_EQ("alias address", vkGetBufferDeviceAddress(c.device, &ai), tbi.addressRange.address);
    }
    vkDestroyBuffer(c.device, texels.buffer, NULL);
    texels.buffer = VK_NULL_HANDLE;
    /* Texel descriptors for other data, in heap slots the shader doesn't read: a view freed with the buffer would
     * give its resource ID to one of these. */
    for (uint32_t d = 0; d < 8; d++)
    {
        struct vkbuf decoy = vkctx_buffer(&c, 256, HEAP_USAGE);
        for (uint32_t i = 0; i < 64; i++)
            ((float *)decoy.map)[i] = -1000.0f;
        VkTexelBufferDescriptorInfoEXT dti = { VK_STRUCTURE_TYPE_TEXEL_BUFFER_DESCRIPTOR_INFO_EXT, NULL, VK_FORMAT_R32_SFLOAT,
                                               { address_of(&c, &decoy), 256 } };
        VkResourceDescriptorInfoEXT dres = { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,
                                             { .pTexelBuffer = &dti } };
        VkHostAddressRangeEXT ddst = { rh + 2048 + d * img, img };
        CHECK(vkWriteResourceDescriptorsEXT(c.device, 1, &dres, &ddst));
    }

    /* Samplers: nearest at sampler heap index 2 (tex), index 7 (tex2's). */
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSamplerCreateInfo scis[2] = { sci, sci };
    VkHostAddressRangeEXT smpDst[2] = { { sh + 2 * smp, smp }, { sh + 7 * smp, smp } };
    CHECK(vkWriteSamplerDescriptorsEXT(c.device, 2, scis, smpDst));

    /* tex2 takes a combined index (image 5 in the low 20 bits, sampler 7 above) from the indirect buffer, word 1. */
    ((uint32_t *)indices.map)[1] = 5u | (7u << 20);

    VkDescriptorSetAndBindingMappingEXT maps[6];
    maps[0] = mapping(0, VK_SPIRV_RESOURCE_TYPE_READ_WRITE_STORAGE_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT);
    maps[0].sourceData.pushAddressOffset = 0;
    maps[1] = mapping(1, VK_SPIRV_RESOURCE_TYPE_UNIFORM_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_RESOURCE_HEAP_DATA_EXT);
    maps[1].sourceData.heapData = (VkDescriptorMappingSourceHeapDataEXT){ 1024, 8 };
    maps[2] = mapping(2, VK_SPIRV_RESOURCE_TYPE_COMBINED_SAMPLED_IMAGE_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT);
    maps[2].sourceData.pushIndex.heapOffset = 0;
    maps[2].sourceData.pushIndex.pushOffset = 12;
    maps[2].sourceData.pushIndex.heapIndexStride = img;
    maps[2].sourceData.pushIndex.samplerHeapOffset = 0;
    maps[2].sourceData.pushIndex.samplerPushOffset = 16;
    maps[2].sourceData.pushIndex.samplerHeapIndexStride = smp;
    maps[3] = mapping(3, VK_SPIRV_RESOURCE_TYPE_READ_ONLY_STORAGE_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT);
    maps[3].sourceData.constantOffset.heapOffset = 64;
    maps[3].sourceData.constantOffset.heapArrayStride = buf;
    maps[4] = mapping(4, VK_SPIRV_RESOURCE_TYPE_SAMPLED_IMAGE_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_CONSTANT_OFFSET_EXT);
    maps[4].sourceData.constantOffset.heapOffset = 512;
    /* A combined index is split only for combined image samplers. */
    maps[5] = mapping(5, VK_SPIRV_RESOURCE_TYPE_COMBINED_SAMPLED_IMAGE_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_INDIRECT_INDEX_EXT);
    VkDescriptorMappingSourceIndirectIndexEXT *ii = &maps[5].sourceData.indirectIndex;
    ii->pushOffset = 24;
    ii->addressOffset = 4;
    ii->heapIndexStride = img;
    ii->samplerHeapIndexStride = smp;
    ii->useCombinedImageSamplerIndex = VK_TRUE;
    VkShaderDescriptorSetAndBindingMappingInfoEXT mi = { VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT, NULL, 6, maps };
    VkPipelineCreateFlags2CreateInfo flags = { VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO, NULL, VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT };
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, &flags };
    cpi.stage = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &mi, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                                   vkctx_shader(&c, spv), "main", NULL };
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));

    VkCommandBuffer cb = vkctx_begin(&c);
    VkClearColorValue gc = { .float32 = { 0.25f, 0.5f, 0.75f, 1.0f } }, rc = { .float32 = { 1.0f, 0.0f, 0.0f, 1.0f } };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkctx_barrier(cb, green.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkctx_barrier(cb, red.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdClearColorImage(cb, green.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &gc, 1, &range);
    vkCmdClearColorImage(cb, red.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &rc, 1, &range);
    vkctx_barrier(cb, green.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vkctx_barrier(cb, red.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    VkBindHeapInfoEXT rbind = { VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT, NULL, { address_of(&c, &resources), 4096 }, 0, 0 };
    VkBindHeapInfoEXT sbind = { VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT, NULL, { address_of(&c, &samplers), 4096 }, 0, 0 };
    vkCmdBindResourceHeapEXT(cb, &rbind);
    vkCmdBindSamplerHeapEXT(cb, &sbind);
    struct { uint64_t out; uint32_t ubo, image, sampler; float bias; uint64_t indices; } push = {
        address_of(&c, &out), 0, 3, 2, 0.5f, address_of(&c, &indices) };
    VkPushDataInfoEXT pdi = { VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT, NULL, 0, { &push, sizeof(push) } };
    vkCmdPushDataEXT(cb, &pdi);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdDispatch(cb, 2, 1, 1);
    vkctx_submit(&c, cb);

    const float *o = out.map;
    for (uint32_t i = 0; i < 32; i++)
    {
        float in = (i & 1) ? 10.0f * i : (float)i;
        float want = in * 2.0f + 128.0f / 255.0f + (100.0f + i) + 0.5f + 64.0f + 1000.0f;
        if (fabsf(o[i] - want) > 0.01f)
        {
            if (failures++ < 40)
                printf("FAIL value %u: got %f want %f\n", i, o[i], want);
        }
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
