/* GPU test: VK_EXT_ray_tracing_invocation_reorder (hit objects, SPV_EXT_shader_invocation_reorder).
 *   - the feature, and the properties: no reordering (VK_RAY_TRACING_INVOCATION_REORDER_MODE_NONE_EXT)
 *   - a ray tracing pipeline whose ray generation shader, per launch, makes a hit object, writes its getters, and
 *     executes it (reorder.rgen):
 *       0  hitObjectTraceRayEXT to instance 0 (custom index 7, SBT offset 0) triangle 0
 *       1  the same to instance 1 (custom index 9, SBT offset 1) triangle 1; then its SBT record index set to 0
 *       2  a trace that misses, with miss index 1 and the opaque ray flag
 *       3  a trace to instance 2, not opaque, whose any-hit shader ignores the hit: a miss, and the any-hit shader
 *          ran during the trace
 *       4  hitObjectRecordMissEXT
 *       5  hitObjectRecordEmptyEXT: executing it calls nothing
 *       6  hitObjectRecordFromQueryEXT from a ray query, with SBT record index 2
 *       7  a trace with SkipClosestHitShader, executed with hitObjectReorderExecuteEXT: no closest-hit shader; then
 *          hitObjectTraceReorderExecuteEXT
 *     checking the hit/miss/empty state, instance, custom index, primitive, geometry, hit kind, SBT record index, ray
 *     tmin/tmax/flags/origins/directions, transforms, the attributes (barycentrics), the shader record handle (read
 *     through a buffer reference), and what the closest-hit or miss shader then wrote.
 * Twice: with an any-hit shader that uses the payload, which on Apple GPUs with intersection function buffers makes
 * the hit groups intersection functions, and with one that doesn't (reorder_nopayload.rahit), which makes the pipeline
 * trace with an intersection query instead.
 * Ray tracing pipelines need MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1, which this test sets. */
#include "vkcommon.h"
#include <math.h>

static struct vkctx c;
static const char *dir;

#define GET(name) PFN_##name p##name = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)
#define SET(name) p##name = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)
static PFN_vkCreateRayTracingPipelinesKHR pvkCreateRayTracingPipelinesKHR;
static PFN_vkGetRayTracingShaderGroupHandlesKHR pvkGetRayTracingShaderGroupHandlesKHR;
static PFN_vkCmdTraceRaysKHR pvkCmdTraceRaysKHR;
static VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtProps;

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

/* A host-visible buffer with a device address. */
struct dbuf { struct vkbuf b; VkDeviceAddress address; };

static struct dbuf dbuffer(VkDeviceSize size, VkBufferUsageFlags usage)
{
    struct dbuf d = { { 0 } };
    d.b.size = size;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size,
                               usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    CHECK(vkCreateBuffer(c.device, &bci, NULL, &d.b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c.device, d.b.buffer, &req);
    VkMemoryAllocateFlagsInfo flags = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, NULL, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, req.size,
                                 vkctx_memory_type(&c, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    CHECK(vkAllocateMemory(c.device, &mai, NULL, &d.b.memory));
    CHECK(vkBindBufferMemory(c.device, d.b.buffer, d.b.memory, 0));
    CHECK(vkMapMemory(c.device, d.b.memory, 0, VK_WHOLE_SIZE, 0, &d.b.map));
    memset(d.b.map, 0, size);
    VkBufferDeviceAddressInfo bai = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, d.b.buffer };
    d.address = vkGetBufferDeviceAddress(c.device, &bai);
    return d;
}

static void expect_near(const char *what, uint32_t bits, float want)
{
    float got;
    memcpy(&got, &bits, 4);
    if (!(fabsf(got - want) <= 1e-4f) && failures++ < 200)
        printf("FAIL %s: got %g want %g\n", what, got, want);
}

static uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

/* Builds the pipeline with the any-hit shader given, traces, and checks. */
static void run(VkAccelerationStructureKHR tlas, const char *anyHit, int countsAnyHit)
{
    /* The pipeline: groups raygen, miss, miss, hit 0, hit 1, hit 2 (with the any-hit shader). */
    VkShaderModule rgen = shader("reorder_rgen.spv"), rmiss = shader("reorder_rmiss.spv");
    VkShaderModule rchit = shader("reorder_rchit.spv"), rahit = shader(anyHit);
    VkPipelineShaderStageCreateInfo stages[4] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_RAYGEN_BIT_KHR, rgen, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_MISS_BIT_KHR, rmiss, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, rchit, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_ANY_HIT_BIT_KHR, rahit, "main", NULL },
    };
#define GENERAL(s) { VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR, NULL, VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, s, VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR, NULL }
#define HIT(ch, ah) { VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR, NULL, VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR, VK_SHADER_UNUSED_KHR, ch, ah, VK_SHADER_UNUSED_KHR, NULL }
    VkRayTracingShaderGroupCreateInfoKHR groups[6] = { GENERAL(0), GENERAL(1), GENERAL(1), HIT(2, VK_SHADER_UNUSED_KHR), HIT(2, VK_SHADER_UNUSED_KHR), HIT(2, 3) };
    VkDescriptorSetLayoutBinding bindings[2] = {
        { 0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, NULL },
    };
    VkDescriptorSetLayoutCreateInfo dslci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 2, bindings };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dslci, NULL, &dsl));
    VkPipelineLayoutCreateInfo plci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl, 0, NULL };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(c.device, &plci, NULL, &layout));
    VkRayTracingPipelineCreateInfoKHR rtpci = { VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR, NULL, 0, 4, stages, 6, groups, 1,
                                                NULL, NULL, NULL, layout, VK_NULL_HANDLE, 0 };
    VkPipeline pipeline;
    CHECK(pvkCreateRayTracingPipelinesKHR(c.device, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &rtpci, NULL, &pipeline));

    /* The shader binding table: a record's data, after its handle, is 100 + i for hit group i and 200 + i for miss i. */
    uint32_t handleSize = rtProps.shaderGroupHandleSize;
    uint32_t stride = align_up(handleSize + 4, rtProps.shaderGroupHandleAlignment);
    uint32_t base = rtProps.shaderGroupBaseAlignment;
    uint8_t handles[6 * 64];
    CHECK(pvkGetRayTracingShaderGroupHandlesKHR(c.device, pipeline, 0, 6, 6 * handleSize, handles));
    struct dbuf sbt = dbuffer(4096, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR);
    uint32_t sbtStart = (uint32_t)(align_up((uint32_t)(sbt.address % 65536), base) - sbt.address % 65536);
    uint32_t rgenOffset = sbtStart, missOffset = sbtStart + align_up(stride, base), hitOffset = missOffset + align_up(2 * stride, base);
    uint8_t *table = sbt.b.map;
    memcpy(table + rgenOffset, handles, handleSize);
    for (uint32_t i = 0; i < 2; i++)
    {
        memcpy(table + missOffset + i * stride, handles + (1 + i) * handleSize, handleSize);
        *(uint32_t *)(table + missOffset + i * stride + handleSize) = 200 + i;
    }
    for (uint32_t i = 0; i < 3; i++)
    {
        memcpy(table + hitOffset + i * stride, handles + (3 + i) * handleSize, handleSize);
        *(uint32_t *)(table + hitOffset + i * stride + handleSize) = 100 + i;
    }
    VkStridedDeviceAddressRegionKHR rgenRegion = { sbt.address + rgenOffset, stride, stride };
    VkStridedDeviceAddressRegionKHR missRegion = { sbt.address + missOffset, stride, 2 * stride };
    VkStridedDeviceAddressRegionKHR hitRegion = { sbt.address + hitOffset, stride, 3 * stride };
    VkStridedDeviceAddressRegionKHR callableRegion = { 0 };

    enum { LAUNCHES = 8, W = 40 };
    struct dbuf out = dbuffer(LAUNCHES * W * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 2, sizes };
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(c.device, &dpci, NULL, &pool));
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &dsl };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsai, &set));
    VkWriteDescriptorSetAccelerationStructureKHR asWrite = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, NULL, 1, &tlas };
    VkDescriptorBufferInfo outInfo = { out.b.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet writes[2] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &asWrite, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &outInfo, NULL },
    };
    vkUpdateDescriptorSets(c.device, 2, writes, 0, NULL);

    VkCommandBuffer cb = vkctx_begin(&c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, layout, 0, 1, &set, 0, NULL);
    pvkCmdTraceRaysKHR(cb, &rgenRegion, &missRegion, &hitRegion, &callableRegion, LAUNCHES, 1, 1);
    vkctx_submit(&c, cb);

    const uint32_t *o = out.b.map;
    char what[96];
#define R(i, f) o[(i) * W + (f)]
#define EQ(i, f, name, want) do { snprintf(what, sizeof(what), "%s launch %d %s", anyHit, i, name); EXPECT_EQ(what, R(i, f), want); } while (0)
#define NEAR(i, f, name, want) do { snprintf(what, sizeof(what), "%s launch %d %s", anyHit, i, name); expect_near(what, R(i, f), want); } while (0)
    /* What a hit (0, 1, 6) gives. */
    struct { int launch; uint32_t instance, custom, primitive, sbt, record; float wx, wy, ox, oy, tx, u, v; } hits[3] = {
        { 0, 0, 7, 0, 0, 100, -3.5f, -0.5f, -0.5f, -0.5f, -3, 0.25f, 0.25f },
        { 1, 1, 9, 1, 1, 101, 3.5f, 0.5f, 0.5f, 0.5f, 3, 0.5f, 0.25f },
        { 6, 1, 9, 0, 2, 102, 3.25f, -0.5f, 0.25f, -0.5f, 3, 0.625f, 0.25f },
    };
    for (int k = 0; k < 3; k++)
    {
        int i = hits[k].launch;
        EQ(i, 0, "state (hit)", 1);
        EQ(i, 1, "instance id", hits[k].instance);
        EQ(i, 2, "custom index", hits[k].custom);
        EQ(i, 3, "primitive", hits[k].primitive);
        EQ(i, 4, "geometry", 0);
        if (R(i, 5) != 0xfe && R(i, 5) != 0xff) EQ(i, 5, "hit kind", 0xfe);
        EQ(i, 6, "SBT record index", hits[k].sbt);
        NEAR(i, 7, "tmin", 0.1f);
        NEAR(i, 8, "tmax", 5.0f);
        EQ(i, 9, "ray flags", 0);
        NEAR(i, 10, "world origin x", hits[k].wx);
        NEAR(i, 11, "world origin y", hits[k].wy);
        NEAR(i, 12, "world origin z", 0);
        NEAR(i, 13, "object origin x", hits[k].ox);
        NEAR(i, 14, "object origin y", hits[k].oy);
        NEAR(i, 15, "object origin z", -5);
        NEAR(i, 16, "world direction z", 1);
        NEAR(i, 17, "object direction z", 1);
        NEAR(i, 20, "object to world x", hits[k].tx);
        NEAR(i, 21, "object to world z", 5);
        NEAR(i, 22, "world to object x", -hits[k].tx);
        EQ(i, 23, "shader record", hits[k].record);
        NEAR(i, 24, "barycentric u", hits[k].u);
        NEAR(i, 25, "barycentric v", hits[k].v);
    }
    /* Executed: the closest-hit shader of record 0 (launch 0), 0 (launch 1, after setting it) and 2 (launch 6). */
    EQ(0, 26, "executed shader", 1); EQ(0, 27, "executed record", 100); EQ(0, 29, "closest-hit custom index and primitive", 7 * 16 + 0);
    EQ(0, 30, "closest-hit hit kind", R(0, 5)); NEAR(0, 31, "closest-hit t", 5);
    EQ(1, 33, "SBT record index after setting it", 0);
    EQ(1, 26, "executed shader", 1); EQ(1, 27, "executed record", 100); EQ(1, 29, "closest-hit custom index and primitive", 9 * 16 + 1);
    EQ(6, 26, "executed shader", 1); EQ(6, 27, "executed record", 102); EQ(6, 29, "closest-hit custom index and primitive", 9 * 16 + 0);
    EQ(6, 30, "closest-hit hit kind", R(6, 5));

    /* Misses: launch 2 (miss 1, opaque flag), 3 (miss 0, after the any-hit shader ignored the hit), 4 (recorded). */
    EQ(2, 0, "state (miss)", 2); EQ(2, 6, "miss index", 1); EQ(2, 9, "ray flags", 1); NEAR(2, 7, "tmin", 0.1f); NEAR(2, 8, "tmax", 100);
    NEAR(2, 10, "world origin x", 20); NEAR(2, 13, "object origin x", 20); EQ(2, 23, "shader record", 201);
    EQ(2, 26, "executed shader", 2); EQ(2, 27, "executed record", 201); EQ(2, 29, "miss ray flags", 1); NEAR(2, 31, "miss tmax", 100);
    EQ(3, 0, "state (miss)", 2); EQ(3, 6, "miss index", 0); EQ(3, 23, "shader record", 200);
    EQ(3, 1, "instance id (none for a miss)", 0); EQ(3, 2, "custom index (none for a miss)", 0); NEAR(3, 8, "tmax", 100);
    EQ(3, 26, "executed shader", 2); EQ(3, 27, "executed record", 200);
    if (countsAnyHit) { EQ(3, 32, "any-hit calls in the trace", 1); EQ(3, 28, "any-hit calls", 1); }
    EQ(4, 0, "state (miss)", 2); EQ(4, 6, "miss index", 1); EQ(4, 9, "ray flags", 1); NEAR(4, 7, "tmin", 0.25f); NEAR(4, 8, "tmax", 7.5f);
    NEAR(4, 10, "world origin x", 1); NEAR(4, 11, "world origin y", 2); NEAR(4, 12, "world origin z", 3); EQ(4, 23, "shader record", 201);
    EQ(4, 26, "executed shader", 2); EQ(4, 27, "executed record", 201); NEAR(4, 30, "miss world origin y", 2); NEAR(4, 31, "miss tmax", 7.5f);

    /* Empty: nothing executed. */
    EQ(5, 0, "state (empty)", 4);
    EQ(5, 26, "executed shader", 0);

    /* SkipClosestHitShader: a hit, but executing it calls nothing; then trace, reorder and execute: record 2. */
    EQ(7, 0, "state (hit)", 1); EQ(7, 9, "ray flags", 8);
    EQ(7, 26, "executed shader", 0);
    EQ(7, 34, "trace-reorder-execute record", 102); EQ(7, 35, "trace-reorder-execute SBT record index", 2);

    for (int i = 0; i < LAUNCHES; i++)
        printf("%s launch %d: state %u, instance %u, custom %u, primitive %u, SBT %u, record %u, executed %u/%u\n",
               anyHit, i, R(i, 0), R(i, 1), R(i, 2), R(i, 3), R(i, 6), R(i, 23), R(i, 26), R(i, 27));
}

int main(int argc, char **argv)
{
    dir = argc > 1 ? argv[1] : ".";
    setenv("MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING", "1", 0);

    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "mvktest", 1, "mvktest", 1, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL };
    CHECK(vkCreateInstance(&ici, NULL, &c.instance));
    uint32_t n = 1;
    CHECK(vkEnumeratePhysicalDevices(c.instance, &n, &c.physical));
    vkGetPhysicalDeviceMemoryProperties(c.physical, &c.memory);

    VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT reorder = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT };
    VkPhysicalDeviceRayQueryFeaturesKHR rq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, &reorder };
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR, &rq };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rt };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &as };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    vkGetPhysicalDeviceFeatures2(c.physical, &f2);
    printf("features: rayTracingInvocationReorder %u, rayTracingPipeline %u, rayQuery %u\n",
           reorder.rayTracingInvocationReorder, rt.rayTracingPipeline, rq.rayQuery);
    EXPECT_EQ("rayTracingInvocationReorder", reorder.rayTracingInvocationReorder, 1);
    EXPECT_EQ("rayTracingPipeline", rt.rayTracingPipeline, 1);
    EXPECT_EQ("rayQuery", rq.rayQuery, 1);
    EXPECT_EQ("VK_EXT_ray_tracing_invocation_reorder", has_extension("VK_EXT_ray_tracing_invocation_reorder"), 1);
    if (!reorder.rayTracingInvocationReorder || !rt.rayTracingPipeline || !rq.rayQuery)
    {
        printf("FAIL (%d failures)\n", failures);
        return 1;
    }

    VkPhysicalDeviceRayTracingInvocationReorderPropertiesEXT reorderProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_PROPERTIES_EXT };
    rtProps = (VkPhysicalDeviceRayTracingPipelinePropertiesKHR){ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR, &reorderProps };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &rtProps };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    printf("properties: rayTracingInvocationReorderReorderingHint %u, maxShaderBindingTableRecordIndex %u\n",
           reorderProps.rayTracingInvocationReorderReorderingHint, reorderProps.maxShaderBindingTableRecordIndex);
    EXPECT_EQ("rayTracingInvocationReorderReorderingHint", reorderProps.rayTracingInvocationReorderReorderingHint,
              VK_RAY_TRACING_INVOCATION_REORDER_MODE_NONE_EXT);

    VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT wantReorder = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT, NULL, VK_TRUE };
    VkPhysicalDeviceRayQueryFeaturesKHR wantRq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, &wantReorder, VK_TRUE };
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR wantRt = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR, &wantRq, VK_TRUE };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR wantAs = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &wantRt, VK_TRUE };
    VkPhysicalDeviceVulkan12Features wantV12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &wantAs };
    wantV12.bufferDeviceAddress = VK_TRUE;
    const char *ext[8];
    uint32_t extCount = 0;
    ext[extCount++] = "VK_KHR_acceleration_structure";
    ext[extCount++] = "VK_KHR_ray_tracing_pipeline";
    ext[extCount++] = "VK_KHR_ray_query";
    ext[extCount++] = "VK_EXT_ray_tracing_invocation_reorder";
    if (has_extension("VK_KHR_deferred_host_operations")) ext[extCount++] = "VK_KHR_deferred_host_operations";
    if (has_extension("VK_KHR_portability_subset")) ext[extCount++] = "VK_KHR_portability_subset";
    {
        c.queue_family = 0;
        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, c.queue_family, 1, &prio };
        VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &wantV12, 0, 1, &qci, 0, NULL, extCount, ext, NULL };
        CHECK(vkCreateDevice(c.physical, &dci, NULL, &c.device));
        vkGetDeviceQueue(c.device, c.queue_family, 0, &c.queue);
        VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, c.queue_family };
        CHECK(vkCreateCommandPool(c.device, &pci, NULL, &c.pool));
    }
    GET(vkCreateAccelerationStructureKHR);
    GET(vkGetAccelerationStructureBuildSizesKHR);
    GET(vkCmdBuildAccelerationStructuresKHR);
    GET(vkGetAccelerationStructureDeviceAddressKHR);
    SET(vkCreateRayTracingPipelinesKHR);
    SET(vkGetRayTracingShaderGroupHandlesKHR);
    SET(vkCmdTraceRaysKHR);

    /* The bottom level: one geometry of two triangles covering [-1, 1]^2 at z = 0.
     * Triangle 0 is the lower left half (x + y < 0), triangle 1 the upper right. */
    static const float vertices[6][3] = {
        { -1, -1, 0 }, { 1, -1, 0 }, { -1, 1, 0 },
        { 1, -1, 0 }, { 1, 1, 0 }, { -1, 1, 0 },
    };
    struct dbuf vb = dbuffer(sizeof(vertices), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    memcpy(vb.b.map, vertices, sizeof(vertices));
    VkAccelerationStructureGeometryKHR blasGeometry = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_TRIANGLES_KHR };
    blasGeometry.geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, NULL, VK_FORMAT_R32G32B32_SFLOAT,
        { .deviceAddress = vb.address }, 12, 5, VK_INDEX_TYPE_NONE_KHR, { 0 }, { 0 } };
    blasGeometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR blasBuild = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, NULL,
        VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, 0, VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, VK_NULL_HANDLE, VK_NULL_HANDLE,
        1, &blasGeometry, NULL, { 0 } };
    uint32_t blasPrimitives = 2;
    VkAccelerationStructureBuildSizesInfoKHR blasSizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    pvkGetAccelerationStructureBuildSizesKHR(c.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &blasBuild, &blasPrimitives, &blasSizes);
    struct dbuf blasStorage = dbuffer(blasSizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    struct dbuf blasScratch = dbuffer(blasSizes.buildScratchSize + 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR blasInfo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, NULL, 0, blasStorage.b.buffer, 0,
        blasSizes.accelerationStructureSize, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, 0 };
    VkAccelerationStructureKHR blas;
    CHECK(pvkCreateAccelerationStructureKHR(c.device, &blasInfo, NULL, &blas));
    blasBuild.dstAccelerationStructure = blas;
    blasBuild.scratchData.deviceAddress = (blasScratch.address + 255) & ~(VkDeviceAddress)255;
    VkAccelerationStructureDeviceAddressInfoKHR blasAddressInfo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, NULL, blas };
    VkDeviceAddress blasAddress = pvkGetAccelerationStructureDeviceAddressKHR(c.device, &blasAddressInfo);

    /* The top level: instance 0 at x = -3, instance 1 at x = 3, instance 2 (not opaque) at y = 6, all at z = 5. */
    VkAccelerationStructureInstanceKHR instances[3];
    memset(instances, 0, sizeof(instances));
    static const float offsets[3][3] = { { -3, 0, 5 }, { 3, 0, 5 }, { 0, 6, 5 } };
    static const uint32_t customIndices[3] = { 7, 9, 11 };
    for (int i = 0; i < 3; i++)
    {
        for (int r = 0; r < 3; r++)
        {
            instances[i].transform.matrix[r][r] = 1.0f;
            instances[i].transform.matrix[r][3] = offsets[i][r];
        }
        instances[i].instanceCustomIndex = customIndices[i];
        instances[i].mask = 0xff;
        instances[i].instanceShaderBindingTableRecordOffset = i;
        instances[i].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR |
                             (i == 2 ? VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR : 0);
        instances[i].accelerationStructureReference = blasAddress;
    }
    struct dbuf ib = dbuffer(sizeof(instances), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    memcpy(ib.b.map, instances, sizeof(instances));
    VkAccelerationStructureGeometryKHR tlasGeometry = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_INSTANCES_KHR };
    tlasGeometry.geometry.instances = (VkAccelerationStructureGeometryInstancesDataKHR){
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, NULL, VK_FALSE, { .deviceAddress = ib.address } };
    VkAccelerationStructureBuildGeometryInfoKHR tlasBuild = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, NULL,
        VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 0, VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, VK_NULL_HANDLE, VK_NULL_HANDLE,
        1, &tlasGeometry, NULL, { 0 } };
    uint32_t tlasPrimitives = 3;
    VkAccelerationStructureBuildSizesInfoKHR tlasSizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    pvkGetAccelerationStructureBuildSizesKHR(c.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlasBuild, &tlasPrimitives, &tlasSizes);
    struct dbuf tlasStorage = dbuffer(tlasSizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
    struct dbuf tlasScratch = dbuffer(tlasSizes.buildScratchSize + 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkAccelerationStructureCreateInfoKHR tlasInfo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, NULL, 0, tlasStorage.b.buffer, 0,
        tlasSizes.accelerationStructureSize, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 0 };
    VkAccelerationStructureKHR tlas;
    CHECK(pvkCreateAccelerationStructureKHR(c.device, &tlasInfo, NULL, &tlas));
    tlasBuild.dstAccelerationStructure = tlas;
    tlasBuild.scratchData.deviceAddress = (tlasScratch.address + 255) & ~(VkDeviceAddress)255;

    VkCommandBuffer cb = vkctx_begin(&c);
    VkAccelerationStructureBuildRangeInfoKHR blasRange = { 2, 0, 0, 0 }, tlasRange = { 3, 0, 0, 0 };
    const VkAccelerationStructureBuildRangeInfoKHR *blasRanges = &blasRange, *tlasRanges = &tlasRange;
    pvkCmdBuildAccelerationStructuresKHR(cb, 1, &blasBuild, &blasRanges);
    VkMemoryBarrier asBarrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                  VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         0, 1, &asBarrier, 0, NULL, 0, NULL);
    pvkCmdBuildAccelerationStructuresKHR(cb, 1, &tlasBuild, &tlasRanges);
    vkctx_submit(&c, cb);

    run(tlas, "reorder_rahit.spv", 1);
    run(tlas, "reorder_nopayload_rahit.spv", 0);
    printf(failures ? "FAIL (%d failures)\n" : "PASS (%d failures)\n", failures);
    return failures ? 1 : 0;
}
