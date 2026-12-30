/* GPU test: renderings without attachments whose render area is the largest framebuffer, as VKD3D-Proton gives a
 * D3D12 pass that only writes from its shaders. Every fragment inside the viewports and scissors must run once,
 * wherever they are set: before the rendering, in it, more than once, by the pipeline, upside down, and by the scissor
 * alone. Prints the time of such a rendering, which must be that of what it draws, not of its area. */
#include "vkcommon.h"
#include <time.h>

#define GRID 512
#define AREA 32768
#define PASSES 100

static struct vkctx c;
static VkPipelineLayout layout;
static VkShaderModule vs, fs;

static VkPipeline make_pipeline(const VkViewport *viewport, const VkRect2D *scissor)
{
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", NULL },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, viewport, 1, scissor };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, viewport ? 0 : 2, dyn };
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stages, &vi, &ia, NULL, &vp, &rs, &ms, NULL,
                                         NULL, &dy, layout };
    VkPipeline p;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &p));
    return p;
}

static void begin(VkCommandBuffer cb)
{
    VkRenderingInfo ri = { VK_STRUCTURE_TYPE_RENDERING_INFO, NULL, 0, { { 0, 0 }, { AREA, AREA } }, 1 };
    vkCmdBeginRendering(cb, &ri);
}

static void set(VkCommandBuffer cb, float x, float y, float w, float h, int32_t sx, int32_t sy, uint32_t sw, uint32_t sh)
{
    VkViewport v = { x, y, w, h, 0, 1 };
    VkRect2D s = { { sx, sy }, { sw, sh } };
    vkCmdSetViewport(cb, 0, 1, &v);
    vkCmdSetScissor(cb, 0, 1, &s);
}

static struct vkbuf counts;

/* Checks that the pixels of the rectangle (inclusive to exclusive) were each drawn `times`, and no others. */
static void expect(const char *what, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t times)
{
    const uint32_t *n = counts.map;
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < GRID; y++)
        for (uint32_t x = 0; x < GRID; x++)
            wrong += n[y * GRID + x] != (x >= x0 && x < x1 && y >= y0 && y < y1 ? times : 0);
    EXPECT_EQ(what, wrong, 0);
    memset(counts.map, 0, counts.size);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    v13.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    f2.features.fragmentStoresAndAtomics = VK_TRUE;
    vkctx_init(&c, &f2, NULL, 0);
    snprintf(path, sizeof(path), "%s/fullscreen_vert.spv", dir);
    vs = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/emptyrender_frag.spv", dir);
    fs = vkctx_shader(&c, path);

    counts = vkctx_buffer(&c, GRID * GRID * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    memset(counts.map, 0, counts.size);
    VkDescriptorSetLayoutBinding binding = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo sli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &binding };
    VkDescriptorSetLayout sl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &sli, NULL, &sl));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &sl };
    VkDescriptorSet ds;
    CHECK(vkAllocateDescriptorSets(c.device, &dai, &ds));
    VkDescriptorBufferInfo bi = { counts.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, ds, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL };
    vkUpdateDescriptorSets(c.device, 1, &w, 0, NULL);
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &sl, 1, &pcr };
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &layout));

    VkViewport fixed_viewport = { 300, 40, 50, 60, 0, 1 };
    VkRect2D fixed_scissor = { { 0, 0 }, { AREA, AREA } };
    VkPipeline dynamic = make_pipeline(NULL, NULL);
    VkPipeline fixed = make_pipeline(&fixed_viewport, &fixed_scissor);
    enum { BEFORE, INSIDE, TWICE, BY_PIPELINE, UPSIDE_DOWN, SCISSORED, CASES };

    for (int k = 0; k < CASES; k++)
    {
        VkCommandBuffer cb = vkctx_begin(&c);
        uint32_t grid = GRID;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &ds, 0, NULL);
        vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4, &grid);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, dynamic);
        if (k == BEFORE) set(cb, 100, 200, 32, 48, 0, 0, AREA, AREA);
        else set(cb, 0, 0, 1, 1, 0, 0, 1, 1);
        begin(cb);
        switch (k)
        {
        case INSIDE: set(cb, 401, 7, 100, 480, 0, 0, AREA, AREA); break;
        case TWICE:
            set(cb, 10, 10, 20, 20, 0, 0, AREA, AREA);
            vkCmdDraw(cb, 3, 1, 0, 0);
            set(cb, 10, 10, 400, 450, 10, 10, 20, 20);
            break;
        case BY_PIPELINE: vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, fixed); break;
        case UPSIDE_DOWN: set(cb, 0, 320, 256, -100, 0, 0, AREA, AREA); break;
        case SCISSORED: set(cb, 0, 0, AREA, AREA, 60, 70, 200, 300); break;
        }
        vkCmdDraw(cb, 3, 1, 0, 0);
        vkCmdEndRendering(cb);
        vkctx_submit(&c, cb);
        switch (k)
        {
        case BEFORE: expect("viewport set before", 100, 200, 132, 248, 1); break;
        case INSIDE: expect("viewport set in the rendering", 401, 7, 501, 487, 1); break;
        case TWICE: expect("two viewports", 10, 10, 30, 30, 2); break;
        case BY_PIPELINE: expect("the pipeline's viewport", 300, 40, 350, 100, 1); break;
        case UPSIDE_DOWN: expect("negative height", 0, 220, 256, 320, 1); break;
        case SCISSORED: expect("scissor", 60, 70, 260, 370, 1); break;
        }
    }

    double best = 1e9;
    for (int run = 0; run < 5; run++)
    {
        VkCommandBuffer cb = vkctx_begin(&c);
        uint32_t grid = GRID;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &ds, 0, NULL);
        vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4, &grid);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, dynamic);
        for (int i = 0; i < PASSES; i++)
        {
            begin(cb);
            set(cb, 0, 0, 256, 256, 0, 0, 256, 256);
            vkCmdDraw(cb, 3, 1, 0, 0);
            vkCmdEndRendering(cb);
        }
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        vkctx_submit(&c, cb);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
        if (ms < best) best = ms;
    }
    expect("the timed renderings", 0, 0, 256, 256, 5 * PASSES);
    printf("%.3f ms for each rendering of 256 x 256 in %u x %u\n", best / PASSES, AREA, AREA);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
