/* GPU test: ray queries in a geometry shader (a Metal mesh function). Each of 65536 primitives traces a ray and stores
 * the number of hits into a buffer and an image, so that a lost primitive, store or hit shows. Metal's compiler crashed
 * on these. Ray tracing needs MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1, which this test sets. */
#include "vkcommon.h"

#define SIZE 256
#define COUNT (SIZE * SIZE)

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

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    char path[1024];
    setenv("MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING", "1", 0);
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_deferred_host_operations", "VK_KHR_acceleration_structure", "VK_KHR_ray_query" };
    VkPhysicalDeviceRayQueryFeaturesKHR rq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rq, VK_TRUE };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &as };
    v13.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13 };
    v12.bufferDeviceAddress = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    f2.features.geometryShader = f2.features.vertexPipelineStoresAndAtomics = f2.features.shaderTessellationAndGeometryPointSize = VK_TRUE;
    vkctx_init(&c, &f2, de, 4);

    const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    VkDeviceAddress va, ia, blas, tlas;
    struct vkbuf vertices = buffer(36, input, &va), instances = buffer(sizeof(VkAccelerationStructureInstanceKHR), input, &ia);
    memcpy(vertices.map, (float[]){ 0, 0, 0, SIZE, 0, 0, 0, SIZE, 0 }, 36);
    VkAccelerationStructureGeometryKHR g = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, NULL, VK_GEOMETRY_TYPE_TRIANGLES_KHR };
    g.geometry.triangles = (VkAccelerationStructureGeometryTrianglesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR, NULL,
        VK_FORMAT_R32G32B32_SFLOAT, { va }, 12, 2, VK_INDEX_TYPE_NONE_KHR };
    build(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, &g, &blas);
    VkAccelerationStructureInstanceKHR instance = { { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } } }, 0, 0xff, 0, 0, blas };
    memcpy(instances.map, &instance, sizeof(instance));
    memset(&g.geometry, 0, sizeof(g.geometry));
    g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    g.geometry.instances = (VkAccelerationStructureGeometryInstancesDataKHR){ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR, NULL, VK_FALSE, { ia } };
    VkAccelerationStructureKHR scene = build(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, &g, &tlas);

    VkDescriptorSetLayoutBinding binds[3] = {
        { 0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_GEOMETRY_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_GEOMETRY_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_GEOMETRY_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo slci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 3, binds };
    VkDescriptorSetLayout set_layout;
    CHECK(vkCreateDescriptorSetLayout(c.device, &slci, NULL, &set_layout));
    VkPipelineLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &set_layout };
    VkPipelineLayout layout;
    CHECK(vkCreatePipelineLayout(c.device, &lci, NULL, &layout));
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 3, ps };
    VkDescriptorPool pool;
    CHECK(vkCreateDescriptorPool(c.device, &dpci, NULL, &pool));
    VkDescriptorSetAllocateInfo dsai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, pool, 1, &set_layout };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsai, &set));
    struct vkimg img = vkctx_image(&c, VK_FORMAT_R32_UINT, SIZE, SIZE, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    struct vkimg rt = vkctx_image(&c, VK_FORMAT_R8G8B8A8_UNORM, 16, 16, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    struct vkbuf results = vkctx_buffer(&c, 4 * COUNT, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    VkWriteDescriptorSetAccelerationStructureKHR wa = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, NULL, 1, &scene };
    VkDescriptorImageInfo ii = { VK_NULL_HANDLE, img.view, VK_IMAGE_LAYOUT_GENERAL };
    VkDescriptorBufferInfo bi = { results.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w[3] = {
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &wa, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, NULL, NULL, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii, NULL, NULL },
        { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL },
    };
    vkUpdateDescriptorSets(c.device, 3, w, 0, NULL);

    VkPipelineShaderStageCreateInfo stages[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_VERTEX_BIT, VK_NULL_HANDLE, "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_GEOMETRY_BIT, VK_NULL_HANDLE, "main", NULL },
    };
    snprintf(path, sizeof(path), "%s/fullscreen_vert.spv", dir);
    stages[0].module = vkctx_shader(&c, path);
    snprintf(path, sizeof(path), "%s/gsquery_geom.spv", dir);
    stages[1].module = vkctx_shader(&c, path);
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ias = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, NULL, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkViewport v = { 0, 0, 16, 16, 0, 1 };
    VkRect2D s = { { 0, 0 }, { 16, 16 } };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, NULL, 0, 1, &v, 1, &s };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, NULL, 0, VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState att = { 0 };
    VkPipelineColorBlendStateCreateInfo blend = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, NULL, 0, VK_FALSE, 0, 1, &att };
    VkPipelineRenderingCreateInfo ri = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, NULL, 0, 1, &rt.format };
    VkGraphicsPipelineCreateInfo gpi = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri, 0, 2, stages, &vi, &ias, NULL, &vp, &rs, &ms, NULL, &blend, NULL, layout };
    VkPipeline pipeline;
    CHECK(vkCreateGraphicsPipelines(c.device, VK_NULL_HANDLE, 1, &gpi, NULL, &pipeline));

    VkCommandBuffer cb = vkctx_begin(&c);
    vkctx_barrier(cb, rt.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    vkctx_begin_rendering(cb, &rt);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 0, NULL);
    vkCmdDraw(cb, 3 * COUNT, 1, 0, 0);
    vkCmdEndRendering(cb);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    struct vkbuf rb = vkctx_readback(&c, cb, &img, 4);
    vkctx_submit(&c, cb);

    const uint32_t *o = results.map, *t = rb.map;
    int lost = 0, wrong = 0, lost_texels = 0, wrong_texels = 0;
    for (int i = 0; i < COUNT; i++) {
        uint32_t want = 1000 + (i % SIZE + i / SIZE + 0.5 < SIZE);
        lost += o[i] < 1000;
        wrong += o[i] >= 1000 && o[i] != want;
        lost_texels += t[i] < 1000;
        wrong_texels += t[i] >= 1000 && t[i] != want;
    }
    EXPECT_EQ("buffer stores lost", lost, 0);
    EXPECT_EQ("wrong hits in the buffer", wrong, 0);
    EXPECT_EQ("image stores lost", lost_texels, 0);
    EXPECT_EQ("wrong hits in the image", wrong_texels, 0);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
