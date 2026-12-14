/* GPU test: acceleration structure descriptors that are updated after the set is bound
 * (descriptorBindingAccelerationStructureUpdateAfterBind). A command buffer is recorded with one scene in each descriptor,
 * the descriptors are then changed, and the dispatch has to trace the new ones. Most of the array is never written
 * (partially bound). Ray tracing needs MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1, which this test sets. */
#include "vkcommon.h"

#define COUNT 4096
#define SCENES 100000

static struct vkctx c;

static struct vkbuf buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkDeviceAddress *address)
{
    struct vkbuf b = { 0 };
    b.size = size;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    CHECK(vkCreateBuffer(c.device, &bci, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c.device, b.buffer, &req);
    VkMemoryAllocateFlagsInfo flags = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, NULL, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, req.size,
                                 vkctx_memory_type(&c, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    CHECK(vkAllocateMemory(c.device, &mai, NULL, &b.memory));
    CHECK(vkBindBufferMemory(c.device, b.buffer, b.memory, 0));
    CHECK(vkMapMemory(c.device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.map));
    memset(b.map, 0, size);
    VkBufferDeviceAddressInfo bai = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b.buffer };
    *address = vkGetBufferDeviceAddress(c.device, &bai);
    return b;
}

#define GET(name) PFN_##name p##name = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)

static VkAccelerationStructureKHR build(VkAccelerationStructureTypeKHR type, VkAccelerationStructureGeometryKHR *geometry, VkDeviceAddress *address)
{
    GET(vkGetAccelerationStructureBuildSizesKHR); GET(vkCreateAccelerationStructureKHR); GET(vkCmdBuildAccelerationStructuresKHR); GET(vkGetAccelerationStructureDeviceAddressKHR);
    uint32_t one = 1;
    VkAccelerationStructureBuildGeometryInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    info.type = type;
    info.geometryCount = 1;
    info.pGeometries = geometry;
    VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    pvkGetAccelerationStructureBuildSizesKHR(c.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &one, &sizes);
    VkDeviceAddress unused, scratch;
    struct vkbuf storage = buffer(sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, &unused);
    buffer(sizes.buildScratchSize + 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &scratch);
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, NULL, 0, storage.buffer, 0, sizes.accelerationStructureSize, type };
    CHECK(pvkCreateAccelerationStructureKHR(c.device, &ci, NULL, &info.dstAccelerationStructure));
    info.scratchData.deviceAddress = (scratch + 255) & ~(VkDeviceAddress)255;
    VkAccelerationStructureBuildRangeInfoKHR range = { 1, 0, 0, 0 };
    const VkAccelerationStructureBuildRangeInfoKHR *ranges = &range;
    VkCommandBuffer cb = vkctx_begin(&c);
    pvkCmdBuildAccelerationStructuresKHR(cb, 1, &info, &ranges);
    vkctx_submit(&c, cb);
    VkAccelerationStructureDeviceAddressInfoKHR ai = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, NULL, info.dstAccelerationStructure };
    *address = pvkGetAccelerationStructureDeviceAddressKHR(c.device, &ai);
    return info.dstAccelerationStructure;
}

static VkAccelerationStructureKHR make_scene(VkDeviceAddress blas, uint32_t mask)
{
    VkDeviceAddress ia, unused;
    struct vkbuf instances = buffer(sizeof(VkAccelerationStructureInstanceKHR), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, &ia);
    VkAccelerationStructureInstanceKHR instance = { { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } } }, 0, mask, 0, 0, blas };
    memcpy(instances.map, &instance, sizeof(instance));
    VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_INSTANCES_KHR };
    g.geometry.instances = (VkAccelerationStructureGeometryInstancesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, NULL, VK_FALSE, { ia } };
    return build(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, &g, &unused);
}

static void write_scenes(VkDescriptorSet set, VkAccelerationStructureKHR even, VkAccelerationStructureKHR odd)
{
    VkAccelerationStructureKHR scenes[4] = { even, odd, even, odd };
    VkWriteDescriptorSetAccelerationStructureKHR wa = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, NULL, 4, scenes };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &wa, set, 0, 0, 4, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL };
    vkUpdateDescriptorSets(c.device, 1, &w, 0, NULL);
}

static int wrong(const uint32_t *results, uint32_t odd_hits)
{
    int n = 0;
    for (uint32_t i = 0; i < COUNT; i++) n += results[i] != 1000 + ((i & 1) == odd_hits);
    return n;
}

int main(int argc, char **argv)
{
    setenv("MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING", "1", 0);
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_deferred_host_operations", "VK_KHR_acceleration_structure", "VK_KHR_ray_query" };
    VkPhysicalDeviceRayQueryFeaturesKHR rq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rq, VK_TRUE };
    as.descriptorBindingAccelerationStructureUpdateAfterBind = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &as };
    v12.bufferDeviceAddress = v12.descriptorIndexing = v12.runtimeDescriptorArray = v12.descriptorBindingPartiallyBound = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    vkctx_init(&c, &f2, de, 4);

    VkPhysicalDeviceAccelerationStructurePropertiesKHR ap = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &ap };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    EXPECT_EQ("at least 500000 descriptors", ap.maxDescriptorSetUpdateAfterBindAccelerationStructures >= 500000, 1);

    VkDeviceAddress va, blas;
    struct vkbuf vertices = buffer(36, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, &va);
    memcpy(vertices.map, (float[]){ 0, 0, 0, 1, 0, 0, 0, 1, 0 }, 36);
    VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_TRIANGLES_KHR };
    g.geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, NULL,
        VK_FORMAT_R32G32B32_SFLOAT, { va }, 12, 2, VK_INDEX_TYPE_NONE_KHR };
    build(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, &g, &blas);
    VkAccelerationStructureKHR hit = make_scene(blas, 0xff), miss = make_scene(blas, 0);

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, SCENES, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorBindingFlags flags[2] = { VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT, 0 };
    VkDescriptorSetLayoutBindingFlagsCreateInfo fci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, NULL, 2, flags };
    VkDescriptorSetLayoutCreateInfo slci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &fci, VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT, 2, binds };
    VkDescriptorSetLayoutSupport support = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT };
    vkGetDescriptorSetLayoutSupport(c.device, &slci, &support);
    EXPECT_EQ("layout supported", support.supported, 1);
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(c.device, &slci, NULL, &set_layout));
    VkPipelineLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(c.device, &lci, NULL, &layout));
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, SCENES }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT, 1, 2, ps };
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(c.device, &dpci, NULL, &pool));
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &set_layout };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsai, &set));
    struct vkbuf results = vkctx_buffer(&c, 4 * COUNT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkDescriptorBufferInfo bi = { results.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL };
    vkUpdateDescriptorSets(c.device, 1, &w, 0, NULL);

    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, vkctx_shader(&c, argc > 1 ? argv[1] : "asafterbind_comp.spv"), "main", NULL }, layout };
    VkPipeline pipeline;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipeline));

    for (int odd_hits = 0; odd_hits < 2; odd_hits++) {
        memset(results.map, 0, 4 * COUNT);
        write_scenes(set, odd_hits ? hit : miss, odd_hits ? miss : hit);
        VkCommandBuffer cb = vkctx_begin(&c);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, NULL);
        vkCmdDispatch(cb, COUNT / 64, 1, 1);
        CHECK(vkEndCommandBuffer(cb));
        write_scenes(set, odd_hits ? miss : hit, odd_hits ? hit : miss);
        VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 0, NULL, NULL, 1, &cb, 0, NULL };
        CHECK(vkQueueSubmit(c.queue, 1, &si, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(c.queue));
        EXPECT_EQ(odd_hits ? "wrong results, odd scenes hit" : "wrong results, even scenes hit", wrong(results.map, odd_hits), 0);
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
