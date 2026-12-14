/* GPU test: acceleration structure updates and copies whose destination was never built, or is smaller than a build
 * needs. Each case moves a mesh or its instance to a new depth, and a ray then has to find it there. Ray tracing needs
 * MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1, which this test sets. */
#include "vkcommon.h"

#define TRIANGLES 4096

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

static PFN_vkCreateAccelerationStructureKHR create_as;
static PFN_vkCmdBuildAccelerationStructuresKHR cmd_build;
static PFN_vkCmdCopyAccelerationStructureKHR cmd_copy;
static PFN_vkCmdWriteAccelerationStructuresPropertiesKHR cmd_properties;
static PFN_vkGetAccelerationStructureBuildSizesKHR build_sizes;
static PFN_vkGetAccelerationStructureDeviceAddressKHR as_address;

static const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

struct accel {
    VkAccelerationStructureKHR handle;
    VkAccelerationStructureTypeKHR type;
    VkAccelerationStructureGeometryKHR geometry;
    uint32_t count;
    VkDeviceAddress address;
};

static struct accel make(VkAccelerationStructureTypeKHR type, VkAccelerationStructureGeometryKHR geometry, uint32_t count, VkDeviceSize size)
{
    struct accel a = { VK_NULL_HANDLE, type, geometry, count, 0 };
    VkDeviceAddress unused;
    struct vkbuf storage = buffer(size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, &unused);
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, NULL, 0, storage.buffer, 0, size, type };
    CHECK(create_as(c.device, &ci, NULL, &a.handle));
    VkAccelerationStructureDeviceAddressInfoKHR ai = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, NULL, a.handle };
    a.address = as_address(c.device, &ai);
    return a;
}

static VkAccelerationStructureBuildGeometryInfoKHR build_info(const struct accel *a, const struct accel *source)
{
    VkAccelerationStructureBuildGeometryInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    info.type = a->type;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    info.mode = source ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.srcAccelerationStructure = source ? source->handle : VK_NULL_HANDLE;
    info.dstAccelerationStructure = a->handle;
    info.geometryCount = 1;
    info.pGeometries = &a->geometry;
    return info;
}

static VkAccelerationStructureBuildSizesInfoKHR sizes_of(const struct accel *a)
{
    VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    VkAccelerationStructureBuildGeometryInfoKHR info = build_info(a, NULL);
    build_sizes(c.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &a->count, &sizes);
    return sizes;
}

static void barrier(VkCommandBuffer cb)
{
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

/* Builds a, or updates it from source. */
static void build(VkCommandBuffer cb, const struct accel *a, const struct accel *source)
{
    VkAccelerationStructureBuildSizesInfoKHR sizes = sizes_of(a);
    VkDeviceAddress scratch;
    buffer((source ? sizes.updateScratchSize : sizes.buildScratchSize) + 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &scratch);
    VkAccelerationStructureBuildGeometryInfoKHR info = build_info(a, source);
    info.scratchData.deviceAddress = (scratch + 255) & ~(VkDeviceAddress)255;
    VkAccelerationStructureBuildRangeInfoKHR range = { a->count, 0, 0, 0 };
    const VkAccelerationStructureBuildRangeInfoKHR *ranges = &range;
    cmd_build(cb, 1, &info, &ranges);
    barrier(cb);
}

static void copy(VkCommandBuffer cb, const struct accel *from, const struct accel *to, VkCopyAccelerationStructureModeKHR mode)
{
    VkCopyAccelerationStructureInfoKHR ci = { VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR, NULL, from->handle, to->handle, mode };
    cmd_copy(cb, &ci);
    barrier(cb);
}

static struct vkbuf vertices[2];
static VkAccelerationStructureGeometryKHR meshes[2];

/* A fan of triangles at a depth of 0 or 5; the ray hits the first one. */
static void make_mesh(int i)
{
    VkDeviceAddress va;
    vertices[i] = buffer(36 * TRIANGLES, input, &va);
    float *v = vertices[i].map;
    for (int t = 0; t < TRIANGLES; t++, v += 9) {
        float x = t % 64 * 2, y = t / 64 * 2, z = i * 5.0f;
        memcpy(v, (float[]){ x, y, z, x + 1, y, z, x, y + 1, z }, 36);
    }
    meshes[i] = (VkAccelerationStructureGeometryKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_TRIANGLES_KHR };
    meshes[i].geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, NULL,
        VK_FORMAT_R32G32B32_SFLOAT, { va }, 12, 3 * TRIANGLES - 1, VK_INDEX_TYPE_NONE_KHR };
}

static VkAccelerationStructureGeometryKHR make_instance(VkDeviceAddress blas, float depth)
{
    VkDeviceAddress ia;
    struct vkbuf instances = buffer(sizeof(VkAccelerationStructureInstanceKHR), input, &ia);
    VkAccelerationStructureInstanceKHR instance = { { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, depth } } }, 0, 0xff, 0, 0, blas };
    memcpy(instances.map, &instance, sizeof(instance));
    VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_INSTANCES_KHR };
    g.geometry.instances = (VkAccelerationStructureGeometryInstancesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, NULL, VK_FALSE, { ia } };
    return g;
}

static struct accel make_sized(VkAccelerationStructureTypeKHR type, VkAccelerationStructureGeometryKHR geometry, uint32_t count)
{
    struct accel a = { VK_NULL_HANDLE, type, geometry, count, 0 };
    return make(type, geometry, count, sizes_of(&a).accelerationStructureSize);
}

static VkDeviceSize query_size(const struct accel *a, VkQueryType type)
{
    VkQueryPoolCreateInfo qci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, type, 1, 0 };
    VkQueryPool pool;
    CHECK(vkCreateQueryPool(c.device, &qci, NULL, &pool));
    VkCommandBuffer cb = vkctx_begin(&c);
    vkCmdResetQueryPool(cb, pool, 0, 1);
    cmd_properties(cb, 1, &a->handle, type, pool, 0);
    vkctx_submit(&c, cb);
    VkDeviceSize size = 0;
    CHECK(vkGetQueryPoolResults(c.device, pool, 0, 1, sizeof(size), &size, sizeof(size), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT));
    return size;
}

static VkPipeline pipeline;
static VkPipelineLayout layout;
static PFN_vkCmdPushDescriptorSetKHR push_set;
static struct vkbuf results;

static void trace(VkCommandBuffer cb, const struct accel *scene, uint32_t index)
{
    VkWriteDescriptorSetAccelerationStructureKHR wa = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, NULL, 1, &scene->handle };
    VkDescriptorBufferInfo bi = { results.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w[2] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &wa, VK_NULL_HANDLE, 0, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, VK_NULL_HANDLE, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL },
    };
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    push_set(cb, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 2, w);
    vkCmdPushConstants(cb, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &index);
    vkCmdDispatch(cb, 1, 1, 1);
    barrier(cb);
}

/* Traces the mesh through an instance of its own. */
static void trace_mesh(VkCommandBuffer cb, const struct accel *blas, uint32_t index)
{
    struct accel scene = make_sized(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, make_instance(blas->address, 0), 1);
    build(cb, &scene, NULL);
    trace(cb, &scene, index);
}

int main(int argc, char **argv)
{
    setenv("MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING", "1", 0);
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_deferred_host_operations", "VK_KHR_acceleration_structure", "VK_KHR_ray_query", "VK_KHR_push_descriptor" };
    VkPhysicalDeviceRayQueryFeaturesKHR rq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rq, VK_TRUE };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &as };
    v12.bufferDeviceAddress = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    vkctx_init(&c, &f2, de, 5);
#define LOAD(var, name) var = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)
    LOAD(create_as, vkCreateAccelerationStructureKHR);
    LOAD(cmd_build, vkCmdBuildAccelerationStructuresKHR);
    LOAD(cmd_copy, vkCmdCopyAccelerationStructureKHR);
    LOAD(cmd_properties, vkCmdWriteAccelerationStructuresPropertiesKHR);
    LOAD(build_sizes, vkGetAccelerationStructureBuildSizesKHR);
    LOAD(as_address, vkGetAccelerationStructureDeviceAddressKHR);
    LOAD(push_set, vkCmdPushDescriptorSetKHR);

    VkDescriptorSetLayoutBinding binds[2] = {
        { 0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo slci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, 2, binds };
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(c.device, &slci, NULL, &set_layout));
    VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 4 };
    VkPipelineLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout, 1, &pr };
    CHECK(vkCreatePipelineLayout(c.device, &lci, NULL, &layout));
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, vkctx_shader(&c, argc > 1 ? argv[1] : "asupdate_comp.spv"), "main", NULL }, layout };
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipeline));
    results = vkctx_buffer(&c, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    const VkAccelerationStructureTypeKHR bottom = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, top = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    make_mesh(0);
    make_mesh(1);
    struct accel mesh = make_sized(bottom, meshes[0], TRIANGLES);
    VkCommandBuffer cb = vkctx_begin(&c);
    build(cb, &mesh, NULL);
    vkctx_submit(&c, cb);
    VkDeviceSize full = sizes_of(&mesh).accelerationStructureSize, compact = query_size(&mesh, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR);
    VkDeviceSize serialized = query_size(&mesh, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_SERIALIZATION_SIZE_KHR);
    printf("sizes: %llu built, %llu compacted, %llu serialized\n", (unsigned long long)full, (unsigned long long)compact, (unsigned long long)serialized);

    cb = vkctx_begin(&c);
    /* 0: updated into a structure that was never built */
    struct accel moved = make_sized(bottom, meshes[1], TRIANGLES);
    build(cb, &moved, &mesh);
    trace_mesh(cb, &moved, 0);
    /* 1: compacted, 2: then updated in place */
    struct accel compacted = make(bottom, meshes[1], TRIANGLES, compact);
    copy(cb, &mesh, &compacted, VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR);
    trace_mesh(cb, &compacted, 1);
    build(cb, &compacted, &compacted);
    trace_mesh(cb, &compacted, 2);
    /* 3: a compacted structure updated into a new one of the same size */
    struct accel compacted_source = make(bottom, meshes[0], TRIANGLES, compact), compacted_moved = make(bottom, meshes[1], TRIANGLES, compact);
    copy(cb, &mesh, &compacted_source, VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR);
    build(cb, &compacted_moved, &compacted_source);
    trace_mesh(cb, &compacted_moved, 3);
    /* 4: the instance updated into a structure that was never built, and 5: the source, which stays as it was */
    struct accel scene = make_sized(top, make_instance(mesh.address, 0), 1), scene_moved = make_sized(top, make_instance(mesh.address, 7), 1);
    build(cb, &scene, NULL);
    build(cb, &scene_moved, &scene);
    trace(cb, &scene_moved, 4);
    trace(cb, &scene, 5);
    /* 6: copied into a structure as large as the serialized one, which is smaller */
    struct accel cloned = make(bottom, meshes[0], TRIANGLES, serialized);
    copy(cb, &mesh, &cloned, VK_COPY_ACCELERATION_STRUCTURE_MODE_CLONE_KHR);
    trace_mesh(cb, &cloned, 6);
    vkctx_submit(&c, cb);

    static const struct { const char *what; float depth; } want[] = {
        { "mesh updated into a new structure", 15 }, { "compacted mesh", 10 }, { "compacted mesh updated in place", 15 },
        { "compacted mesh updated into a new structure", 15 }, { "instance updated into a new structure", 17 }, { "source of the instance update", 10 },
        { "mesh copied into a smaller structure", 10 },
    };
    const float *got = results.map;
    for (int i = 0; i < 7; i++) EXPECT_EQ(want[i].what, (long long)(got[i] * 16 + (got[i] < 0 ? -0.5f : 0.5f)), (long long)(want[i].depth * 16));
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
