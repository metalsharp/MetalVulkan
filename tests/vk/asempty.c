/* GPU test: meshes as DOOM Eternal builds them. A part of a mesh that is not loaded yet is an empty geometry: no
 * triangles, and null addresses, which Vulkan does not look at then. Packed 6-byte UNORM16 vertices, 16-bit indices at an
 * offset that is not a multiple of 4, and a transform for each part. Ray tracing needs
 * MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1, which this test sets. Any argument adds a ray through an instance whose
 * mesh was never built, which must miss rather than hang the GPU. Uses asupdate's shader. */
#include "vkcommon.h"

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

struct mesh {
    VkAccelerationStructureKHR handle;
    VkAccelerationStructureTypeKHR type;
    uint32_t parts;
    VkAccelerationStructureGeometryKHR geometry[3];
    VkAccelerationStructureBuildRangeInfoKHR range[3];
    VkDeviceAddress address;
};

static void barrier(VkCommandBuffer cb)
{
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}

static VkAccelerationStructureBuildGeometryInfoKHR build_info(const struct mesh *m, const struct mesh *source)
{
    VkAccelerationStructureBuildGeometryInfoKHR info = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    info.type = m->type;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = source ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.srcAccelerationStructure = source ? source->handle : VK_NULL_HANDLE;
    info.dstAccelerationStructure = m->handle;
    info.geometryCount = m->parts;
    info.pGeometries = m->geometry;
    return info;
}

static VkAccelerationStructureBuildSizesInfoKHR sizes_of(const struct mesh *m)
{
    uint32_t counts[3];
    for (uint32_t i = 0; i < m->parts; i++) counts[i] = m->range[i].primitiveCount;
    VkAccelerationStructureBuildSizesInfoKHR sizes = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    VkAccelerationStructureBuildGeometryInfoKHR info = build_info(m, NULL);
    build_sizes(c.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, counts, &sizes);
    return sizes;
}

static void create(struct mesh *m, VkAccelerationStructureTypeKHR type, VkDeviceSize size)
{
    VkDeviceAddress unused;
    m->type = type;
    if (!size) size = sizes_of(m).accelerationStructureSize;
    struct vkbuf storage = buffer(size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, &unused);
    VkAccelerationStructureCreateInfoKHR ci = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, NULL, 0, storage.buffer, 0, size, type };
    CHECK(create_as(c.device, &ci, NULL, &m->handle));
    VkAccelerationStructureDeviceAddressInfoKHR ai = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, NULL, m->handle };
    m->address = as_address(c.device, &ai);
}

/* Builds count meshes in one command, or updates one from source. */
static void build(VkCommandBuffer cb, struct mesh *const *m, uint32_t count, const struct mesh *source)
{
    VkAccelerationStructureBuildGeometryInfoKHR info[8];
    const VkAccelerationStructureBuildRangeInfoKHR *ranges[8];
    for (uint32_t i = 0; i < count; i++) {
        VkAccelerationStructureBuildSizesInfoKHR sizes = sizes_of(m[i]);
        VkDeviceAddress scratch;
        buffer((source ? sizes.updateScratchSize : sizes.buildScratchSize) + 256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &scratch);
        info[i] = build_info(m[i], source);
        info[i].scratchData.deviceAddress = (scratch + 255) & ~(VkDeviceAddress)255;
        ranges[i] = m[i]->range;
    }
    cmd_build(cb, count, info, ranges);
    barrier(cb);
}

static VkAccelerationStructureGeometryKHR triangles(VkFormat format, VkDeviceSize stride, VkDeviceAddress vertices, VkDeviceAddress indices, VkDeviceAddress transform, uint32_t max)
{
    VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_TRIANGLES_KHR };
    g.geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, NULL,
        format, { vertices }, stride, max, VK_INDEX_TYPE_UINT16, { indices }, { transform } };
    return g;
}

static void add(struct mesh *m, VkAccelerationStructureGeometryKHR g, uint32_t count)
{
    m->geometry[m->parts] = g;
    m->range[m->parts++].primitiveCount = count;
}

/* as the game leaves it: the indices' type is UINT16, whose value is 0 */
static void add_empty(struct mesh *m) { add(m, triangles(VK_FORMAT_R32G32B32_SFLOAT, 12, 0, 0, 0, 1), 0); }

static VkDeviceAddress indices(uint32_t misalign)
{
    VkDeviceAddress a;
    struct vkbuf b = buffer(64, input, &a);
    uint16_t *i = (uint16_t *)((char *)b.map + misalign);
    i[0] = 0; i[1] = 1; i[2] = 2; i[3] = 2; i[4] = 1; i[5] = 3;
    return a + misalign;
}

static VkAccelerationStructureGeometryKHR float_part(float z)
{
    VkDeviceAddress va;
    struct vkbuf b = buffer(48, input, &va);
    memcpy(b.map, (float[]){ 0, 0, z, 1, 0, z, 0, 1, z, 1, 1, z }, 48);
    return triangles(VK_FORMAT_R32G32B32_SFLOAT, 12, va, indices(0), 0, 3);
}

/* 0 to 1 in each axis, then scaled by 2 and moved to a depth of z */
static VkAccelerationStructureGeometryKHR packed_part(float z)
{
    VkDeviceAddress va, ta;
    struct vkbuf b = buffer(64, input, &va), t = buffer(64, input, &ta);
    memcpy((char *)b.map + 6, (uint16_t[]){ 0, 0, 0x8000, 0xffff, 0, 0x8000, 0, 0xffff, 0x8000, 0xffff, 0xffff, 0x8000 }, 24);
    memcpy(t.map, (float[]){ 2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, z - 1 }, 48);
    return triangles(VK_FORMAT_R16G16B16A16_UNORM, 6, va + 6, indices(2), ta, 3);
}

static VkPipeline pipeline;
static VkPipelineLayout layout;
static PFN_vkCmdPushDescriptorSetKHR push_set;
static struct vkbuf results;

/* A ray through an instance of the mesh. */
static void trace(VkCommandBuffer cb, const struct mesh *blas, uint32_t index)
{
    VkDeviceAddress ia;
    struct vkbuf instances = buffer(sizeof(VkAccelerationStructureInstanceKHR), input, &ia);
    VkAccelerationStructureInstanceKHR instance = { { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } } }, 0, 0xff, 0, 0, blas->address };
    memcpy(instances.map, &instance, sizeof(instance));
    struct mesh *scene = calloc(1, sizeof(*scene));
    VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_INSTANCES_KHR };
    g.geometry.instances = (VkAccelerationStructureGeometryInstancesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, NULL, VK_FALSE, { ia } };
    add(scene, g, 1);
    create(scene, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 0);
    build(cb, &scene, 1, NULL);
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
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, vkctx_shader(&c, "asupdate_comp.spv"), "main", NULL }, layout };
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipeline));
    results = vkctx_buffer(&c, 64, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

    const VkAccelerationStructureTypeKHR bottom = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    enum { EMPTY_FIRST, EMPTY_LAST, ONLY_EMPTY, PACKED, MESHES };
    static struct mesh m[MESHES], moved, compacted[MESHES], unbuilt;
    add_empty(&m[EMPTY_FIRST]); add(&m[EMPTY_FIRST], float_part(0), 2);
    add(&m[EMPTY_LAST], float_part(1), 2); add_empty(&m[EMPTY_LAST]);
    add_empty(&m[ONLY_EMPTY]);
    add_empty(&m[PACKED]); add(&m[PACKED], packed_part(3), 2); add(&m[PACKED], packed_part(6), 2);
    moved = m[EMPTY_FIRST]; moved.geometry[1] = float_part(5);
    struct mesh *all[MESHES];
    for (int i = 0; i < MESHES; i++) { create(&m[i], bottom, 0); all[i] = &m[i]; }
    create(&moved, bottom, 0);

    VkQueryPoolCreateInfo qci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, MESHES, 0 };
    VkQueryPool pool;
    CHECK(vkCreateQueryPool(c.device, &qci, NULL, &pool));
    VkCommandBuffer cb = vkctx_begin(&c);
    vkCmdResetQueryPool(cb, pool, 0, MESHES);
    build(cb, all, MESHES, NULL);
    for (int i = 0; i < MESHES; i++) { cmd_properties(cb, 1, &m[i].handle, qci.queryType, pool, i); trace(cb, &m[i], i); }
    struct mesh *update = &moved;
    build(cb, &update, 1, &m[EMPTY_FIRST]);
    trace(cb, &moved, MESHES);
    vkctx_submit(&c, cb);
    VkDeviceSize size[MESHES] = { 0 };
    CHECK(vkGetQueryPoolResults(c.device, pool, 0, MESHES, sizeof(size), size, 8, VK_QUERY_RESULT_64_BIT));
    cb = vkctx_begin(&c);
    for (int i = 0; i < MESHES; i++) {
        printf("mesh %d: %llu bytes compacted\n", i, (unsigned long long)size[i]);
        create(&compacted[i], bottom, size[i] ? size[i] : 256);
        VkCopyAccelerationStructureInfoKHR ci = { VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR, NULL, m[i].handle, compacted[i].handle, VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR };
        cmd_copy(cb, &ci); barrier(cb);
        trace(cb, &compacted[i], MESHES + 1 + i);
    }
    vkctx_submit(&c, cb);

    static const struct { const char *what; float depth; } want[] = {
        { "empty part first", 10 }, { "empty part last", 11 }, { "nothing but an empty part", -1 }, { "packed vertices and transforms", 13 }, { "updated", 15 },
        { "compacted, empty part first", 10 }, { "compacted, empty part last", 11 }, { "compacted, only empty", -1 }, { "compacted, packed", 13 }, { "instance of a mesh never built", -1 },
    };
    const float *got = results.map;
    for (int i = 0; i < 9; i++) EXPECT_EQ(want[i].what, (long long)(got[i] * 16 + (got[i] < 0 ? -0.5f : 0.5f)), (long long)(want[i].depth * 16));
    if (argc > 1) {
        add(&unbuilt, float_part(0), 2);
        create(&unbuilt, bottom, 0);
        cb = vkctx_begin(&c); trace(cb, &unbuilt, 9); vkctx_submit(&c, cb);
        EXPECT_EQ(want[9].what, (long long)(got[9] * 16), (long long)(want[9].depth * 16));
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
