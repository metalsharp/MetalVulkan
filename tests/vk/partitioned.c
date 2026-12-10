/* GPU test: VK_EXT_shader_subgroup_partitioned. Reductions and scans over partitions of a 32-wide subgroup, and over a
 * ballot naming inactive lanes, which are left out. Assumes 32-wide subgroups (Apple GPUs). */
#include "vkcommon.h"
#include <math.h>

struct data { float fin[32]; uint32_t iin[32]; float fout[32][6]; uint32_t iout[32][6]; uint32_t ballots[32][4]; };

static int close_to(float got, float want) { return got == want || fabsf(got - want) <= 1e-5f * fmaxf(1.0f, fabsf(want)); }

int main(int argc, char **argv)
{
    const char *spv = argc > 1 ? argv[1] : "partitioned_comp.spv";
    struct vkctx c;
    VkPhysicalDeviceShaderSubgroupPartitionedFeaturesEXT part = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_PARTITIONED_FEATURES_EXT };
    part.shaderSubgroupPartitioned = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &part };
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_EXT_shader_subgroup_partitioned", "VK_NV_shader_subgroup_partitioned" };
    vkctx_init(&c, &f2, de, 3);

    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &b };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl, 0, NULL };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.stage = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                                   vkctx_shader(&c, spv), "main", NULL };
    cpi.layout = pl;
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dsa = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsa, &set));
    struct vkbuf buf = vkctx_buffer(&c, sizeof(struct data), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorBufferInfo bi = { buf.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL };
    vkUpdateDescriptorSets(c.device, 1, &w, 0, NULL);

    struct data *d = buf.map;
    memset(d, 0, sizeof(*d));
    srand(7);
    for (int l = 0; l < 32; l++)
    {
        d->fin[l] = 0.5f + (float)rand() / 2147483648.0f;
        d->iin[l] = (uint32_t)rand();
    }

    VkCommandBuffer cb = vkctx_begin(&c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
    vkCmdDispatch(cb, 1, 1, 1);
    vkctx_submit(&c, cb);

    for (uint32_t l = 0; l < 32; l++)
    {
        char what[64];
        uint32_t mask = 0;
        float fmin = INFINITY, fsum = 0, fincl = 0, fexclmax = -INFINITY, fprod = 1;
        uint32_t imin = ~0u, isum = 0, iincl = 0, iexclxor = 0, imax = 0;
        for (uint32_t j = 0; j < 32; j++)
        {
            if (j % 3 == l % 3)
            {
                mask |= 1u << j;
                fmin = fminf(fmin, d->fin[j]);
                fsum += d->fin[j];
                imin = d->iin[j] < imin ? d->iin[j] : imin;
                isum += d->iin[j];
                if (j <= l) { fincl += d->fin[j]; iincl += d->iin[j]; }
                if (j < l) { fexclmax = fmaxf(fexclmax, d->fin[j]); iexclxor ^= d->iin[j]; }
            }
            if ((j & 1) == 0)
            {
                fprod *= d->fin[j];
                imax = d->iin[j] > imax ? d->iin[j] : imax;
            }
        }
        snprintf(what, sizeof(what), "lane %u partition", l);
        EXPECT_EQ(what, d->ballots[l][0], mask);
        const char *fnames[] = { "float min", "float add", "float inclusive add", "float exclusive max", "float mul (even lanes)" };
        float fwant[] = { fmin, fsum, fincl, fexclmax, fprod };
        for (int k = 0; k < 5; k++)
        {
            if (k == 4 && (l & 1)) continue;
            if (!close_to(d->fout[l][k], fwant[k]) && failures++ < 200)
                printf("FAIL lane %u %s: got %.9g want %.9g\n", l, fnames[k], d->fout[l][k], fwant[k]);
        }
        const char *inames[] = { "uint min", "uint add", "uint inclusive add", "uint exclusive xor", "uint max (even lanes)" };
        uint32_t iwant[] = { imin, isum, iincl, iexclxor, imax };
        for (int k = 0; k < 5; k++)
        {
            if (k == 4 && (l & 1)) continue;
            snprintf(what, sizeof(what), "lane %u %s", l, inames[k]);
            EXPECT_EQ(what, d->iout[l][k], iwant[k]);
        }
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
