/* GPU test: a value that one lane of a subgroup sets and broadcasts, from a variable that the other lanes leave
 * undefined. SPIR-V allows that; in MSL it let the compiler run the one lane's code on all of them. */
#include "vkcommon.h"

#define GROUPS 4
#define LANES 64

int main(int argc, char **argv)
{
    struct vkctx c;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    static const char *const de[] = { "VK_KHR_portability_subset" };
    vkctx_init(&c, &f2, de, 1);
    struct vkbuf out = vkctx_buffer(&c, 4096, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(out.map, 0, 4096);

    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &b };
    VkDescriptorSetLayout l;
    CHECK(vkCreateDescriptorSetLayout(c.device, &li, NULL, &l));
    VkPipelineLayoutCreateInfo pi = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &l, 0, NULL };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pi, NULL, &pl));
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.module = vkctx_shader(&c, argc > 1 ? argv[1] : "undefbroadcast_comp.spv");
    ci.stage.pName = "main";
    ci.layout = pl;
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &ci, NULL, &pipe));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &l };
    VkDescriptorSet ds;
    CHECK(vkAllocateDescriptorSets(c.device, &ai, &ds));
    VkDescriptorBufferInfo bi = { out.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet wr = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL };
    vkUpdateDescriptorSets(c.device, 1, &wr, 0, NULL);

    VkCommandBuffer cb = vkctx_begin(&c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cb, GROUPS, 1, 1);
    vkctx_submit(&c, cb);

    VkPhysicalDeviceSubgroupProperties sp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &sp };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    const uint32_t *p = out.map, subgroups = GROUPS * LANES / sp.subgroupSize;
    EXPECT_EQ("subgroups that counted", p[0], subgroups);
    for (uint32_t i = 0; i < LANES; i++)
        if (p[1 + i] >= subgroups) { printf("  lane %u: turn %u of %u\n", i, p[1 + i], subgroups); failures++; break; }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
