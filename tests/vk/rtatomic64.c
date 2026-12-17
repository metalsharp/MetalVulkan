/* GPU test: 64-bit atomics in the ray generation, closest hit, miss and any-hit shaders of a ray tracing pipeline,
 * and a payload with a struct that holds an array of vec3 (Metal's packed_float3) and is written whole.
 * 128 x 128 launches: the even ones hit a triangle, whose any-hit shader runs once, and the odd ones miss.
 *   counters[0 to 3] (ray generation, closest hit, miss, any-hit): each invocation adds 0x100000001 and counts the
 *     old value's low half in seen[], so every value must come up exactly once, and the sum carries into the high half.
 *   table: four launches share each 64-bit key and insert it with a compare and swap, which only one may win.
 *   wrong: launches whose payload didn't come back as the hit or miss shader should have written it.
 * Ray tracing pipelines need MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1, which this test sets. */
#include "vkcommon.h"

static struct vkctx c;
static const char *dir;

#define GET(name) PFN_##name p##name = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)

static VkShaderModule shader(const char *name)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    return vkctx_shader(&c, path);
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

static uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

int main(int argc, char **argv)
{
    dir = argc > 1 ? argv[1] : ".";
    setenv("MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING", "1", 0);

    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rt, VK_TRUE };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &as };
    v12.bufferDeviceAddress = VK_TRUE;
    v12.shaderBufferInt64Atomics = VK_TRUE;
    VkPhysicalDeviceFeatures2 want = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    want.features.shaderInt64 = VK_TRUE;
    const char *ext[] = { "VK_KHR_acceleration_structure", "VK_KHR_ray_tracing_pipeline", "VK_KHR_deferred_host_operations" };
    vkctx_init(&c, &want, ext, 3);
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &rtProps };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);

    GET(vkCreateAccelerationStructureKHR);
    GET(vkGetAccelerationStructureBuildSizesKHR);
    GET(vkCmdBuildAccelerationStructuresKHR);
    GET(vkGetAccelerationStructureDeviceAddressKHR);
    GET(vkCreateRayTracingPipelinesKHR);
    GET(vkGetRayTracingShaderGroupHandlesKHR);
    GET(vkCmdTraceRaysKHR);

    /* One triangle around the z axis, in one instance at z = 5. Not opaque, so the any-hit shader runs. */
    static const float vertices[3][3] = { { -2, -2, 0 }, { 2, -2, 0 }, { 0, 2, 0 } };
    struct dbuf vb = dbuffer(sizeof(vertices), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    memcpy(vb.b.map, vertices, sizeof(vertices));
    VkAccelerationStructureGeometryKHR blasGeometry = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_TRIANGLES_KHR };
    blasGeometry.geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, NULL, VK_FORMAT_R32G32B32_SFLOAT,
        { .deviceAddress = vb.address }, 12, 2, VK_INDEX_TYPE_NONE_KHR, { 0 }, { 0 } };
    blasGeometry.flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
    VkAccelerationStructureBuildGeometryInfoKHR blasBuild = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, NULL,
        VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, 0, VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, VK_NULL_HANDLE, VK_NULL_HANDLE,
        1, &blasGeometry, NULL, { 0 } };
    uint32_t blasPrimitives = 1;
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

    VkAccelerationStructureInstanceKHR instances[1];
    memset(instances, 0, sizeof(instances));
    for (int r = 0; r < 3; r++)
        instances[0].transform.matrix[r][r] = 1.0f;
    instances[0].transform.matrix[2][3] = 5;
    instances[0].mask = 0xff;
    instances[0].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instances[0].accelerationStructureReference = blasAddress;
    struct dbuf ib = dbuffer(sizeof(instances), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
    memcpy(ib.b.map, instances, sizeof(instances));
    VkAccelerationStructureGeometryKHR tlasGeometry = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_INSTANCES_KHR };
    tlasGeometry.geometry.instances = (VkAccelerationStructureGeometryInstancesDataKHR){
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, NULL, VK_FALSE, { .deviceAddress = ib.address } };
    VkAccelerationStructureBuildGeometryInfoKHR tlasBuild = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR, NULL,
        VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 0, VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR, VK_NULL_HANDLE, VK_NULL_HANDLE,
        1, &tlasGeometry, NULL, { 0 } };
    uint32_t tlasPrimitives = 1;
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
    VkAccelerationStructureBuildRangeInfoKHR blasRange = { 1, 0, 0, 0 }, tlasRange = { 1, 0, 0, 0 };
    const VkAccelerationStructureBuildRangeInfoKHR *blasRanges = &blasRange, *tlasRanges = &tlasRange;
    pvkCmdBuildAccelerationStructuresKHR(cb, 1, &blasBuild, &blasRanges);
    VkMemoryBarrier asBarrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                  VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         0, 1, &asBarrier, 0, NULL, 0, NULL);
    pvkCmdBuildAccelerationStructuresKHR(cb, 1, &tlasBuild, &tlasRanges);
    vkctx_submit(&c, cb);

    enum { SIZE = 128, COUNT = SIZE * SIZE, SLOTS = 8192 };
    struct dbuf counters = dbuffer(64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    struct dbuf seen = dbuffer(4 * COUNT * sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    struct dbuf table = dbuffer(SLOTS * sizeof(uint64_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    const VkShaderStageFlags all = VK_SHADER_STAGE_RAYGEN_BIT_KHR | VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                                   VK_SHADER_STAGE_MISS_BIT_KHR | VK_SHADER_STAGE_ANY_HIT_BIT_KHR;
    VkDescriptorSetLayoutBinding bindings[4] = {
        { 0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, all, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, all, NULL },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, all, NULL },
        { 3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, all, NULL },
    };
    VkDescriptorSetLayoutCreateInfo slci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 4, bindings };
    VkDescriptorSetLayout setLayout;
    CHECK(vkCreateDescriptorSetLayout(c.device, &slci, NULL, &setLayout));
    VkPipelineLayoutCreateInfo plci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &setLayout, 0, NULL };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(c.device, &plci, NULL, &layout));
    VkDescriptorPoolSize sizes[2] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 } };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 2, sizes };
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(c.device, &dpci, NULL, &pool));
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &setLayout };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsai, &set));
    VkWriteDescriptorSetAccelerationStructureKHR asWrite = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, NULL, 1, &tlas };
    VkDescriptorBufferInfo buffers[3] = { { counters.b.buffer, 0, VK_WHOLE_SIZE }, { seen.b.buffer, 0, VK_WHOLE_SIZE }, { table.b.buffer, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet writes[2] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &asWrite, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &buffers[0], NULL },
    };
    vkUpdateDescriptorSets(c.device, 2, writes, 0, NULL);
    for (uint32_t i = 1; i < 3; i++)
    {
        writes[1].dstBinding = i + 1;
        writes[1].pBufferInfo = &buffers[i];
        vkUpdateDescriptorSets(c.device, 1, &writes[1], 0, NULL);
    }

#define STAGE(s, name) { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, s, shader(name), "main", NULL }
    VkPipelineShaderStageCreateInfo stages[4] = {
        STAGE(VK_SHADER_STAGE_RAYGEN_BIT_KHR, "rtatomic64_rgen.spv"),
        STAGE(VK_SHADER_STAGE_MISS_BIT_KHR, "rtatomic64_rmiss.spv"),
        STAGE(VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, "rtatomic64_rchit.spv"),
        STAGE(VK_SHADER_STAGE_ANY_HIT_BIT_KHR, "rtatomic64_rahit.spv"),
    };
#define GENERAL(s) { VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR, NULL, VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, s, VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR, NULL }
    VkRayTracingShaderGroupCreateInfoKHR groups[3] = {
        GENERAL(0), GENERAL(1),
        { VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR, NULL, VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR,
          VK_SHADER_UNUSED_KHR, 2, 3, VK_SHADER_UNUSED_KHR, NULL },
    };
    VkRayTracingPipelineCreateInfoKHR rtpci = { VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR, NULL, 0, 4, stages, 3, groups, 1,
                                                NULL, NULL, NULL, layout, VK_NULL_HANDLE, 0 };
    VkPipeline pipeline;
    CHECK(pvkCreateRayTracingPipelinesKHR(c.device, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &rtpci, NULL, &pipeline));

    uint32_t handleSize = rtProps.shaderGroupHandleSize, base = rtProps.shaderGroupBaseAlignment;
    uint32_t stride = align_up(handleSize, base);
    uint8_t handles[3 * 64];
    CHECK(pvkGetRayTracingShaderGroupHandlesKHR(c.device, pipeline, 0, 3, 3 * handleSize, handles));
    struct dbuf sbt = dbuffer(4096, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR);
    uint32_t start = (uint32_t)(align_up((uint32_t)(sbt.address % 65536), base) - sbt.address % 65536);
    VkStridedDeviceAddressRegionKHR regions[3], callable = { 0 };
    for (uint32_t i = 0; i < 3; i++)
    {
        memcpy((uint8_t *)sbt.b.map + start + i * stride, handles + i * handleSize, handleSize);
        regions[i] = (VkStridedDeviceAddressRegionKHR){ sbt.address + start + i * stride, stride, stride };
    }

    cb = vkctx_begin(&c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, layout, 0, 1, &set, 0, NULL);
    pvkCmdTraceRaysKHR(cb, &regions[0], &regions[1], &regions[2], &callable, SIZE, SIZE, 1);
    vkctx_submit(&c, cb);

    static const char *const names[4] = { "ray generation", "closest hit", "miss", "any-hit" };
    const uint64_t *sums = counters.b.map;
    const uint32_t *marks = seen.b.map;
    for (int k = 0; k < 4; k++)
    {
        uint32_t count = k ? COUNT / 2 : COUNT, once = 0;
        for (uint32_t i = 0; i < count; i++)
            once += marks[k * COUNT + i] == 1;
        printf("%s: sum %#llx, %u of %u values seen once\n", names[k], (unsigned long long)sums[k], once, count);
        EXPECT_EQ(names[k], (uint32_t)sums[k], count);
        EXPECT_EQ(names[k], (uint32_t)(sums[k] >> 32), count);
        EXPECT_EQ(names[k], once, count);
    }
    const uint32_t *after = (const uint32_t *)(sums + 4);
    uint32_t filled = 0;
    for (uint32_t i = 0; i < SLOTS; i++)
        filled += ((const uint64_t *)table.b.map)[i] != 0;
    EXPECT_EQ("keys inserted", after[0], COUNT / 4);
    EXPECT_EQ("table slots filled", filled, COUNT / 4);
    EXPECT_EQ("wrong payloads", after[1], 0);
    printf(failures ? "FAIL (%d failures)\n" : "PASS (%d failures)\n", failures);
    return failures ? 1 : 0;
}
