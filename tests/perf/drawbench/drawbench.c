/* The CPU cost of a draw in MoltenVK: a frame of DRAWS small draws, recorded the way a translation layer records
 * them (DXVK, VKD3D-Proton): push constants and a descriptor set for every draw, another pipeline every 16th.
 * Prints the time to record a frame, and the time from submit until the queue is idle (MoltenVK encodes Metal's
 * commands at submit), as the median of FRAMES frames.
 *   drawbench <dir with drawbench_vert.spv and drawbench_frag.spv> [draws] [frames] */
#include "../../vk/vkcommon.h"
#include <mach/mach_time.h>

#define SETS 64
#define PIPES 8

static double now_ms(void)
{
    static mach_timebase_info_data_t tb;
    if (!tb.denom) mach_timebase_info(&tb);
    return (double)mach_absolute_time() * tb.numer / tb.denom / 1e6;
}
static int cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    int draws = argc > 2 ? atoi(argv[2]) : 20000, frames = argc > 3 ? atoi(argv[3]) : 60;
    char path[1024];
    struct vkctx c;
    vkctx_init(&c, NULL, NULL, 0);

    VkDescriptorSetLayoutBinding bindings[2] = {
        { 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT },
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT },
    };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, bindings };
    VkDescriptorSetLayout dl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dl));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 16 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dl, 1, &pcr };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    snprintf(path, sizeof(path), "%s/drawbench_vert.spv", dir);
    VkShaderModule vs = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/drawbench_frag.spv", dir);
    VkShaderModule fs = vkctx_shader(&c, path);

    VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM;
    VkPipeline pipes[PIPES];
    for (int i = 0; i < PIPES; i++) {
        VkPipelineColorBlendAttachmentState ba = { 0 };
        ba.colorWriteMask = 0xf;
        ba.blendEnable = i & 1;
        ba.srcColorBlendFactor = i & 2 ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
        ba.dstColorBlendFactor = i & 4 ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
        ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &ba };
        pipes[i] = vkctx_graphics_pipeline(&c, pl, vs, fs, rgba, &blend, NULL);
    }

    struct vkimg target = vkctx_image(&c, rgba, 1024, 1024, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    struct vkimg tex = vkctx_image(&c, rgba, 4, 4, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VkSamplerCreateInfo sci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    VkSampler sampler;
    CHECK(vkCreateSampler(c.device, &sci, NULL, &sampler));
    struct vkbuf ubo = vkctx_buffer(&c, SETS * 256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    for (int i = 0; i < SETS; i++) {
        float *t = (float *)((char *)ubo.map + i * 256);
        t[0] = (i & 3) / 3.0f; t[1] = ((i >> 2) & 3) / 3.0f; t[2] = ((i >> 4) & 3) / 3.0f; t[3] = 1;
    }
    VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, SETS }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, SETS } };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, SETS, 2, sizes };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSet sets[SETS];
    for (int i = 0; i < SETS; i++) {
        VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dl };
        CHECK(vkAllocateDescriptorSets(c.device, &dai, &sets[i]));
        VkDescriptorBufferInfo bi = { ubo.buffer, (VkDeviceSize)i * 256, 16 };
        VkDescriptorImageInfo ii = { sampler, tex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w[2] = {
            { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, sets[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, NULL, &bi, NULL },
            { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, sets[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, NULL, NULL },
        };
        vkUpdateDescriptorSets(c.device, 2, w, 0, NULL);
    }
    {
        VkCommandBuffer cb = vkctx_begin(&c);
        vkctx_barrier(cb, tex.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        vkctx_barrier(cb, target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        vkctx_submit(&c, cb);
    }

    double *record = malloc(sizeof(double) * frames), *submit = malloc(sizeof(double) * frames);
    for (int f = -5; f < frames; f++) {    /* five frames to warm up */
        double t0 = now_ms();
        VkCommandBuffer cb = vkctx_begin(&c);
        vkctx_begin_rendering(cb, &target);
        for (int d = 0; d < draws; d++) {
            float offset[4] = { -1.0f + 2.0f * (d % 200) / 200.0f, -1.0f + 2.0f * ((d / 200) % 200) / 200.0f, 0, 0 };
            if (d % 16 == 0) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes[(d / 16) % PIPES]);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &sets[d % SETS], 0, NULL);
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 16, offset);
            vkCmdDraw(cb, 3, 1, 0, 0);
        }
        vkCmdEndRendering(cb);
        CHECK(vkEndCommandBuffer(cb));
        double t1 = now_ms();
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 0, NULL };
        CHECK(vkQueueSubmit(c.queue, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(c.queue));
        double t2 = now_ms();
        vkFreeCommandBuffers(c.device, c.pool, 1, &cb);
        if (f >= 0) { record[f] = t1 - t0; submit[f] = t2 - t1; }
    }
    qsort(record, frames, sizeof(double), cmp);
    qsort(submit, frames, sizeof(double), cmp);
    double r = record[frames / 2], s = submit[frames / 2];
    printf("%d draws: record %.2f ms, submit to idle %.2f ms, both %.2f ms (%.0f ns a draw)\n", draws, r, s, r + s, (r + s) * 1e6 / draws);
    return 0;
}
