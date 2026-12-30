/* GPU test: a pipeline that a draw needs doesn't wait behind the ones made ahead of it. Loading threads make hundreds of
 * pipelines while another thread makes one and draws with it; Metal compiles in the order it is asked. Prints how long the draw waited and
 * how long all took, checks what each pipeline draws, and destroys some that Metal still compiles. */
#include "vkcommon.h"
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#define COUNT 400
#define GONE 32
#define THREADS 8

static struct vkctx c;
static VkPipelineLayout layout;
static uint32_t seed;
static uint32_t value_of(uint32_t i) { return (seed + i * 7919u) | 1u; }

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static VkShaderModule vs, fs;

/* A pipeline of the one fragment shader with a value for its specialization constant. */
static VkPipeline make(uint32_t value)
{
    VkSpecializationMapEntry entry = { 0, 0, 4 };
    VkSpecializationInfo spec = { 1, &entry, 4, &value };
    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", &spec },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, NULL, 1, NULL };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState ba = { 0 };
    ba.colorWriteMask = 0xf;
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &ba };
    VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, NULL, 0, 2, dyn };
    VkFormat format = VK_FORMAT_R32_UINT;
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &format };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stages, &vi, &ia, NULL, &vp, &rs, &ms, NULL,
                                         &blend, &dy, layout };
    VkPipeline p;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &p));
    return p;
}

static VkPipeline pipes[COUNT], gone[GONE];

/* Each thread makes every THREADSth pipeline, as a game's loading threads do. */
static void *make_all(void *arg)
{
    for (uint32_t i = (uint32_t)(uintptr_t)arg; i < COUNT - 1; i += THREADS) pipes[i] = make(value_of(i));
    return NULL;
}
static void *make_gone(void *arg)
{
    for (uint32_t i = (uint32_t)(uintptr_t)arg; i < GONE; i += THREADS) gone[i] = make(value_of(COUNT + 1000 + i));
    return NULL;
}
static pthread_t threads[THREADS];
static void start(void *(*work)(void *))
{
    for (uint32_t t = 0; t < THREADS; t++) pthread_create(&threads[t], NULL, work, (void *)(uintptr_t)t);
}
static void join(void)
{
    for (uint32_t t = 0; t < THREADS; t++) pthread_join(threads[t], NULL);
}

/* Draws one pixel with each pipeline and checks it. */
static void draw(uint32_t first, uint32_t count)
{
    struct vkimg img = vkctx_image(&c, VK_FORMAT_R32_UINT, count, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    VkCommandBuffer cb = vkctx_begin(&c);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vkctx_begin_rendering(cb, &img);
    float t = 1.0f;
    vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4, &t);
    for (uint32_t i = 0; i < count; i++)
    {
        VkRect2D s = { { (int32_t)i, 0 }, { 1, 1 } };
        vkCmdSetScissor(cb, 0, 1, &s);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes[first + i]);
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    vkCmdEndRendering(cb);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
    vkctx_submit(&c, cb);
    for (uint32_t i = 0; i < count; i++)
    {
        char what[48];
        snprintf(what, sizeof(what), "pipeline %u", first + i);
        EXPECT_EQ(what, ((uint32_t *)rb.map)[i], value_of(first + i));
    }
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    vkctx_init(&c, NULL, NULL, 0);
    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 0, NULL, 1, &pcr };
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &layout));
    snprintf(path, sizeof(path), "%s/fullscreen_vert.spv", dir);
    vs = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/needed_frag.spv", dir);
    fs = vkctx_shader(&c, path);

    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    seed = (uint32_t)(t.tv_nsec ^ (t.tv_sec << 20)) & 0x7ffff000u;	/* so that no cache has them */
    if (getenv("NEEDED_SEED")) seed = (uint32_t)strtoul(getenv("NEEDED_SEED"), NULL, 0);
    double t0 = now_ms();
    start(make_all);
    usleep(300000);
    double asked = now_ms();
    pipes[COUNT - 1] = make(value_of(COUNT - 1));
    draw(COUNT - 1, 1);
    double drawn = now_ms();
    join();
    double made = now_ms();
    draw(0, COUNT - 1);
    double all = now_ms();

    /* Pipelines that go before Metal has compiled them. */
    double g0 = now_ms();
    start(make_gone);
    join();
    double g1 = now_ms();
    for (uint32_t i = 0; i < GONE; i++) vkDestroyPipeline(c.device, gone[i], NULL);
    double g2 = now_ms();
    for (uint32_t i = 0; i < COUNT; i++) vkDestroyPipeline(c.device, pipes[i], NULL);
    vkDestroyCommandPool(c.device, c.pool, NULL);
    printf("a needed pipeline drew after %.0f ms; %u made in %.0f ms and drawn after %.0f ms; %u destroyed in %.0f ms (made in %.0f)\n",
           drawn - asked, COUNT, made - t0, all - t0, GONE, g2 - g1, g1 - g0);
    vkDestroyShaderModule(c.device, vs, NULL);
    vkDestroyShaderModule(c.device, fs, NULL);
    double d0 = now_ms();
    vkDestroyDevice(c.device, NULL);
    printf("device destroyed in %.0f ms\n", now_ms() - d0);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
