/* GPU test: VK_EXT_mutable_descriptor_type. One array whose elements are a storage buffer, a uniform buffer, a storage
 * image, and a descriptor that is copied over with another type between dispatches. */
#include "vkcommon.h"

int main(int argc, char **argv)
{
    struct vkctx c;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_EXT_mutable_descriptor_type" };
    VkPhysicalDeviceMutableDescriptorTypeFeaturesEXT mf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MUTABLE_DESCRIPTOR_TYPE_FEATURES_EXT, NULL, VK_TRUE };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &mf };
    vkctx_init(&c, &f2, de, 2);

    VkDescriptorType types[] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
    VkMutableDescriptorTypeListEXT list = { 3, types };
    VkMutableDescriptorTypeCreateInfoEXT mci = { VK_STRUCTURE_TYPE_MUTABLE_DESCRIPTOR_TYPE_CREATE_INFO_EXT, NULL, 1, &list };
    VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_MUTABLE_EXT, 4, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo slci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &mci, 0, 1, &bind };
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(c.device, &slci, NULL, &set_layout));
    VkPushConstantRange range = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
    VkPipelineLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout, 1, &range };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(c.device, &lci, NULL, &layout));
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.stage = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                                   vkctx_shader(&c, argc > 1 ? argv[1] : "mutable_comp.spv"), "main", NULL };
    cpi.layout = layout;
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipeline));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_MUTABLE_EXT, 4 };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, &mci, 0, 1, 1, &ps };
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(c.device, &dpci, NULL, &pool));
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &set_layout };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsai, &set));

    struct vkbuf out = vkctx_buffer(&c, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT), uni = vkctx_buffer(&c, 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    struct vkbuf in = vkctx_buffer(&c, 16, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memcpy(uni.map, (uint32_t[]){ 11, 22, 33, 44 }, 16);
    memcpy(in.map, (uint32_t[]){ 101, 102, 103, 104 }, 16);
    struct vkimg img = vkctx_image(&c, VK_FORMAT_R32_UINT, 4, 1, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkDescriptorBufferInfo bi[3] = { { out.buffer, 0, VK_WHOLE_SIZE }, { uni.buffer, 0, VK_WHOLE_SIZE }, { in.buffer, 0, VK_WHOLE_SIZE } };
    VkDescriptorImageInfo ii = { VK_NULL_HANDLE, img.view, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet w[4] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi[0], NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 1, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &bi[1], NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 2, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii, NULL, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 3, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi[2], NULL },
    };
    vkUpdateDescriptorSets(c.device, 4, w, 0, NULL);

    for (uint32_t pass = 0; pass < 2; pass++) {
        if (pass) {   /* Element 3 becomes a uniform buffer. */
            VkCopyDescriptorSet copy = { VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET, NULL, set, 0, 1, set, 0, 3, 1 };
            vkUpdateDescriptorSets(c.device, 0, NULL, 1, &copy);
        }
        VkCommandBuffer cb = vkctx_begin(&c);
        vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
        VkClearColorValue clear = { .uint32 = { 55 + pass } };
        VkImageSubresourceRange sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdClearColorImage(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, &clear, 1, &sr);
        vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
        vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &pass);
        vkCmdDispatch(cb, 1, 1, 1);
        vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
        vkctx_submit(&c, cb);
        const uint32_t *o = out.map, *t = rb.map;
        EXPECT_EQ("uniform buffer", o[0], 22);
        EXPECT_EQ("storage image load", o[1], 55 + pass);
        EXPECT_EQ(pass ? "copied uniform buffer" : "storage buffer", o[2], pass ? 11 : 103);
        EXPECT_EQ("storage buffer's length", o[3], 16);
        EXPECT_EQ("storage image store", t[0], 77);
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
