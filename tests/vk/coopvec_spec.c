/* GPU test: VK_NV_cooperative_vector vectors sized by specialization constants, one through an operation on a constant.
 * The same shader module runs a small two-layer network at several sizes, short vectors and long ones; each must give
 * the matrix products and the sizes the CPU does.
 *   coopvec_spec <coopvec_spec_comp.spv> */
#include "vkcommon.h"
#include <math.h>

int main(int argc, char **argv)
{
    const char *spv = argc > 1 ? argv[1] : "coopvec_spec_comp.spv";
    VkPhysicalDeviceCooperativeVectorFeaturesNV cvf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_VECTOR_FEATURES_NV, NULL, VK_TRUE, VK_FALSE };
    const char *ext = VK_NV_COOPERATIVE_VECTOR_EXTENSION_NAME;
    struct vkctx c;
    vkctx_init(&c, &cvf, &ext, 1);
    VkShaderModule shader = vkctx_shader(&c, spv);

    struct vkbuf bufs[3];
    VkDescriptorSetLayoutBinding bind[3];
    VkDescriptorBufferInfo bi[3];
    for (uint32_t i = 0; i < 3; i++) {
        bufs[i] = vkctx_buffer(&c, 65536, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        bind[i] = (VkDescriptorSetLayoutBinding){ i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
        bi[i] = (VkDescriptorBufferInfo){ bufs[i].buffer, 0, VK_WHOLE_SIZE };
    }
    float *in = bufs[0].map, *mat = bufs[1].map, *out = bufs[2].map;
    for (uint32_t i = 0; i < 64; i++) in[i] = (float)(i % 7) - 2.0f;
    for (uint32_t i = 0; i < 4096; i++) mat[i] = (float)((i * 37u) % 11u) * 0.25f - 1.0f;

    VkDescriptorSetLayoutCreateInfo sli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 3, bind };
    VkDescriptorSetLayout sl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &sli, NULL, &sl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &sl, 0, NULL };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &sl };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dai, &set));
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, bi, NULL };
    vkUpdateDescriptorSets(c.device, 1, &w, 0, NULL);

    static const uint32_t sizes[][3] = { { 3, 4, 1 }, { 4, 2, 2 }, { 8, 16, 8 }, { 13, 5, 16 }, { 3, 4, 8 } }; /* N, K, hidden / 2 */
    for (uint32_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
        const uint32_t N = sizes[s][0], K = sizes[s][1], hidden = sizes[s][2] * 2;
        VkSpecializationMapEntry entries[3] = { { 0, 0, 4 }, { 1, 4, 4 }, { 2, 8, 4 } };
        VkSpecializationInfo spec = { 3, entries, 12, sizes[s] };
        VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
            { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main", &spec }, pl, VK_NULL_HANDLE, 0 };
        VkPipeline pipe;
        VkResult r = vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe);
        EXPECT_EQ("vkCreateComputePipelines", r, VK_SUCCESS);
        if (r != VK_SUCCESS)
            continue;
        memset(out, 0, 65536);
        VkCommandBuffer cb = vkctx_begin(&c);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
        vkCmdDispatch(cb, 1, 1, 1);
        vkctx_submit(&c, cb);

        float h[64];
        for (uint32_t i = 0; i < hidden; i++) {
            h[i] = 0.0f;
            for (uint32_t k = 0; k < K; k++) h[i] += mat[i * K + k] * in[k];
            h[i] = fmaxf(h[i], 0.0f);
        }
        for (uint32_t i = 0; i < N; i++) {
            float want = 0.5f;
            for (uint32_t k = 0; k < hidden; k++) want += mat[hidden * K + i * hidden + k] * h[k];
            if (fabsf(out[i] - want) > 1e-3f * fmaxf(1.0f, fabsf(want)) && failures++ < 20)
                printf("FAIL sizes %u component %u: got %f want %f\n", s, i, out[i], want);
        }
        EXPECT_EQ("N", (uint32_t)out[N], N);
        EXPECT_EQ("hidden", (uint32_t)out[N + 1], hidden);
        vkDestroyPipeline(c.device, pipe, NULL);
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
