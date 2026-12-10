/* GPU test: VK_EXT_descriptor_heap in a ray tracing pipeline, with every resource from the heaps, push data or the
 * shader records (VkShaderDescriptorSetAndBindingMappingInfoEXT on each stage):
 *   ray generation (heaprt.rgen)
 *     0  the TLAS it traces: in the resource heap, its index in the shader record (HEAP_WITH_SHADER_RECORD_INDEX)
 *     1  a TLAS it queries (ray query): its address in push data (PUSH_ADDRESS)
 *     2  the output buffer: its address in the shader record (SHADER_RECORD_ADDRESS)
 *     3  a uniform buffer: its data in the shader record (SHADER_RECORD_DATA)
 *     4  an input buffer: in the resource heap, its index in push data (HEAP_WITH_PUSH_INDEX)
 *   closest hit (heaprt.rchit): a uniform buffer, its data in the hit record (SHADER_RECORD_DATA)
 *   miss (heaprt.rmiss): a storage buffer in the resource heap, its index in the miss record
 * Launches 0 and 1 hit instances 0 and 1 (custom indices 7 and 9); launch 2 misses. Each writes the payload (the
 * hit record's base plus the custom index, or the miss buffer's value), the query's custom index (99 for none), and
 * mul * v[id] + add from the uniform and input buffers.
 * Ray tracing pipelines need MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING=1, which this test sets. */
#include "vkcommon.h"

static struct vkctx c;
static const char *dir;

#define GET(name) PFN_##name p##name = (PFN_##name)vkGetDeviceProcAddr(c.device, #name)

#define HEAP_USAGE (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | \
                    VK_BUFFER_USAGE_DESCRIPTOR_HEAP_BIT_EXT)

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

static VkDescriptorSetAndBindingMappingEXT mapping(uint32_t binding, VkSpirvResourceTypeFlagsEXT mask, VkDescriptorMappingSourceEXT source)
{
    VkDescriptorSetAndBindingMappingEXT m = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_AND_BINDING_MAPPING_EXT };
    m.descriptorSet = 0;
    m.firstBinding = binding;
    m.bindingCount = 1;
    m.resourceMask = mask;
    m.source = source;
    return m;
}

int main(int argc, char **argv)
{
    dir = argc > 1 ? argv[1] : ".";
    setenv("MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING", "1", 0);

    VkPhysicalDeviceDescriptorHeapFeaturesEXT heapf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT };
    VkPhysicalDeviceRayQueryFeaturesKHR rq = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, &heapf };
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR, &rq };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rt };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &as };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13 };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };

    VkPhysicalDeviceDescriptorHeapPropertiesEXT heapProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_PROPERTIES_EXT };
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtProps = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR, &heapProps };
    VkDeviceSize asDescriptorSize = 0;
    int hasDeferred = 0, hasPortability = 0;
    {
        VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "mvktest", 1, "mvktest", 1, VK_API_VERSION_1_3 };
        VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app };
        VkInstance inst;
        CHECK(vkCreateInstance(&ici, NULL, &inst));
        uint32_t n = 1;
        VkPhysicalDevice pd;
        CHECK(vkEnumeratePhysicalDevices(inst, &n, &pd));
        vkGetPhysicalDeviceFeatures2(pd, &f2);
        printf("features: descriptorHeap %u, rayTracingPipeline %u, rayQuery %u\n", heapf.descriptorHeap,
               rt.rayTracingPipeline, rq.rayQuery);
        EXPECT_EQ("descriptorHeap", heapf.descriptorHeap, VK_TRUE);
        EXPECT_EQ("rayTracingPipeline", rt.rayTracingPipeline, VK_TRUE);
        EXPECT_EQ("rayQuery", rq.rayQuery, VK_TRUE);
        VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &rtProps };
        vkGetPhysicalDeviceProperties2(pd, &p2);
        PFN_vkGetPhysicalDeviceDescriptorSizeEXT getSize =
            (PFN_vkGetPhysicalDeviceDescriptorSizeEXT)vkGetInstanceProcAddr(inst, "vkGetPhysicalDeviceDescriptorSizeEXT");
        asDescriptorSize = getSize ? getSize(pd, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR) : 0;
        /* OpConstantSizeOfEXT of an acceleration structure is a buffer descriptor's size. */
        EXPECT_EQ("acceleration structure descriptor size", asDescriptorSize, heapProps.bufferDescriptorSize);
        uint32_t en = 0;
        vkEnumerateDeviceExtensionProperties(pd, NULL, &en, NULL);
        VkExtensionProperties *e = calloc(en, sizeof(*e));
        vkEnumerateDeviceExtensionProperties(pd, NULL, &en, e);
        for (uint32_t i = 0; i < en; i++)
        {
            hasDeferred |= !strcmp(e[i].extensionName, "VK_KHR_deferred_host_operations");
            hasPortability |= !strcmp(e[i].extensionName, "VK_KHR_portability_subset");
        }
        free(e);
        vkDestroyInstance(inst, NULL);
        if (failures)
        {
            printf("FAIL (%d failures)\n", failures);
            return 1;
        }
    }
    memset(&v12, 0, sizeof(v12));
    v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    v12.pNext = &v13;
    v12.bufferDeviceAddress = VK_TRUE;
    memset(&v13, 0, sizeof(v13));
    v13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    v13.pNext = &as;
    v13.maintenance4 = VK_TRUE;
    as = (VkPhysicalDeviceAccelerationStructureFeaturesKHR){ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rt, VK_TRUE };
    rt = (VkPhysicalDeviceRayTracingPipelineFeaturesKHR){ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR, &rq, VK_TRUE };
    rq = (VkPhysicalDeviceRayQueryFeaturesKHR){ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR, &heapf, VK_TRUE };
    heapf = (VkPhysicalDeviceDescriptorHeapFeaturesEXT){ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_HEAP_FEATURES_EXT, NULL, VK_TRUE };
    const char *ext[8];
    uint32_t extCount = 0;
    ext[extCount++] = "VK_EXT_descriptor_heap";
    ext[extCount++] = "VK_KHR_maintenance5";
    ext[extCount++] = "VK_KHR_acceleration_structure";
    ext[extCount++] = "VK_KHR_ray_tracing_pipeline";
    ext[extCount++] = "VK_KHR_ray_query";
    if (hasDeferred) ext[extCount++] = "VK_KHR_deferred_host_operations";
    if (hasPortability) ext[extCount++] = "VK_KHR_portability_subset";
    VkPhysicalDeviceFeatures2 want = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    vkctx_init(&c, &want, ext, extCount);

    GET(vkCreateAccelerationStructureKHR);
    GET(vkGetAccelerationStructureBuildSizesKHR);
    GET(vkCmdBuildAccelerationStructuresKHR);
    GET(vkGetAccelerationStructureDeviceAddressKHR);
    GET(vkCreateRayTracingPipelinesKHR);
    GET(vkGetRayTracingShaderGroupHandlesKHR);
    GET(vkCmdTraceRaysKHR);
    GET(vkWriteResourceDescriptorsEXT);
    GET(vkCmdBindResourceHeapEXT);
    GET(vkCmdBindSamplerHeapEXT);
    GET(vkCmdPushDataEXT);

    /* The bottom level: two triangles covering [-1, 1]^2 at z = 0. The top level: instance 0 at x = -3 (custom index
     * 7) and instance 1 at x = 3 (custom index 9), both at z = 5 and SBT offset 0. */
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

    VkAccelerationStructureInstanceKHR instances[2];
    memset(instances, 0, sizeof(instances));
    static const float offsets[2] = { -3, 3 };
    static const uint32_t customIndices[2] = { 7, 9 };
    for (int i = 0; i < 2; i++)
    {
        for (int r = 0; r < 3; r++)
            instances[i].transform.matrix[r][r] = 1.0f;
        instances[i].transform.matrix[0][3] = offsets[i];
        instances[i].transform.matrix[2][3] = 5;
        instances[i].instanceCustomIndex = customIndices[i];
        instances[i].mask = 0xff;
        instances[i].flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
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
    uint32_t tlasPrimitives = 2;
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
    VkAccelerationStructureDeviceAddressInfoKHR tlasAddressInfo = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, NULL, tlas };
    VkDeviceAddress tlasAddress = pvkGetAccelerationStructureDeviceAddressKHR(c.device, &tlasAddressInfo);

    VkCommandBuffer cb = vkctx_begin(&c);
    VkAccelerationStructureBuildRangeInfoKHR blasRange = { 2, 0, 0, 0 }, tlasRange = { 2, 0, 0, 0 };
    const VkAccelerationStructureBuildRangeInfoKHR *blasRanges = &blasRange, *tlasRanges = &tlasRange;
    pvkCmdBuildAccelerationStructuresKHR(cb, 1, &blasBuild, &blasRanges);
    VkMemoryBarrier asBarrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                                  VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         0, 1, &asBarrier, 0, NULL, 0, NULL);
    pvkCmdBuildAccelerationStructuresKHR(cb, 1, &tlasBuild, &tlasRanges);
    vkctx_submit(&c, cb);

    /* The resource heap: the input buffer's descriptor at 512 + 2 * buf (push index 2), the TLAS's at 64 + 3 * buf
     * (raygen record index 3), and the miss buffer's at 256 + 1 * buf (miss record index 1). */
    const uint32_t buf = (uint32_t)heapProps.bufferDescriptorSize;
    struct dbuf resources = dbuffer(4096, HEAP_USAGE);
    struct dbuf samplers = dbuffer(4096, HEAP_USAGE);
    struct dbuf in = dbuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    struct dbuf miss = dbuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    struct dbuf out = dbuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    for (uint32_t i = 0; i < 3; i++)
        ((uint32_t *)in.b.map)[i] = 10 * (i + 1);
    ((uint32_t *)miss.b.map)[0] = 555;
    memset(out.b.map, 0xcc, 256);
    char *rh = resources.b.map;
    VkDeviceAddressRangeEXT inRange = { in.address, 256 }, missRange = { miss.address, 256 }, tlasRange_ = { tlasAddress, tlasSizes.accelerationStructureSize };
    VkResourceDescriptorInfoEXT res[3] = {
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, { .pAddressRange = &inRange } },
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, { .pAddressRange = &tlasRange_ } },
        { VK_STRUCTURE_TYPE_RESOURCE_DESCRIPTOR_INFO_EXT, NULL, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, { .pAddressRange = &missRange } },
    };
    VkHostAddressRangeEXT dst[3] = { { rh + 512 + 2 * buf, buf }, { rh + 64 + 3 * buf, asDescriptorSize }, { rh + 256 + 1 * buf, buf } };
    CHECK(pvkWriteResourceDescriptorsEXT(c.device, 3, res, dst));

    /* The mappings, per stage. */
    VkDescriptorSetAndBindingMappingEXT rgenMaps[5];
    rgenMaps[0] = mapping(0, VK_SPIRV_RESOURCE_TYPE_ACCELERATION_STRUCTURE_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_SHADER_RECORD_INDEX_EXT);
    rgenMaps[0].sourceData.shaderRecordIndex.heapOffset = 64;
    rgenMaps[0].sourceData.shaderRecordIndex.shaderRecordOffset = 0;
    rgenMaps[0].sourceData.shaderRecordIndex.heapIndexStride = buf;
    rgenMaps[1] = mapping(1, VK_SPIRV_RESOURCE_TYPE_ACCELERATION_STRUCTURE_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_PUSH_ADDRESS_EXT);
    rgenMaps[1].sourceData.pushAddressOffset = 8;
    rgenMaps[2] = mapping(2, VK_SPIRV_RESOURCE_TYPE_READ_WRITE_STORAGE_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_SHADER_RECORD_ADDRESS_EXT);
    rgenMaps[2].sourceData.shaderRecordAddressOffset = 8;
    rgenMaps[3] = mapping(3, VK_SPIRV_RESOURCE_TYPE_UNIFORM_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_SHADER_RECORD_DATA_EXT);
    rgenMaps[3].sourceData.shaderRecordDataOffset = 16;
    rgenMaps[4] = mapping(4, VK_SPIRV_RESOURCE_TYPE_READ_ONLY_STORAGE_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_PUSH_INDEX_EXT);
    rgenMaps[4].sourceData.pushIndex.heapOffset = 512;
    rgenMaps[4].sourceData.pushIndex.pushOffset = 0;
    rgenMaps[4].sourceData.pushIndex.heapIndexStride = buf;
    VkDescriptorSetAndBindingMappingEXT hitMap = mapping(0, VK_SPIRV_RESOURCE_TYPE_UNIFORM_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_SHADER_RECORD_DATA_EXT);
    hitMap.sourceData.shaderRecordDataOffset = 0;
    VkDescriptorSetAndBindingMappingEXT missMap = mapping(0, VK_SPIRV_RESOURCE_TYPE_READ_ONLY_STORAGE_BUFFER_BIT_EXT, VK_DESCRIPTOR_MAPPING_SOURCE_HEAP_WITH_SHADER_RECORD_INDEX_EXT);
    missMap.sourceData.shaderRecordIndex.heapOffset = 256;
    missMap.sourceData.shaderRecordIndex.shaderRecordOffset = 4;
    missMap.sourceData.shaderRecordIndex.heapIndexStride = buf;
    VkShaderDescriptorSetAndBindingMappingInfoEXT rgenInfo = { VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT, NULL, 5, rgenMaps };
    VkShaderDescriptorSetAndBindingMappingInfoEXT hitInfo = { VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT, NULL, 1, &hitMap };
    VkShaderDescriptorSetAndBindingMappingInfoEXT missInfo = { VK_STRUCTURE_TYPE_SHADER_DESCRIPTOR_SET_AND_BINDING_MAPPING_INFO_EXT, NULL, 1, &missMap };

    VkPipelineShaderStageCreateInfo stages[3] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &rgenInfo, 0, VK_SHADER_STAGE_RAYGEN_BIT_KHR, shader("heaprt_rgen.spv"), "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &missInfo, 0, VK_SHADER_STAGE_MISS_BIT_KHR, shader("heaprt_rmiss.spv"), "main", NULL },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &hitInfo, 0, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR, shader("heaprt_rchit.spv"), "main", NULL },
    };
#define GENERAL(s) { VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR, NULL, VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR, s, VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR, NULL }
    VkRayTracingShaderGroupCreateInfoKHR groups[3] = {
        GENERAL(0), GENERAL(1),
        { VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR, NULL, VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR,
          VK_SHADER_UNUSED_KHR, 2, VK_SHADER_UNUSED_KHR, VK_SHADER_UNUSED_KHR, NULL },
    };
    VkPipelineCreateFlags2CreateInfo flags = { VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO, NULL, VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT };
    VkRayTracingPipelineCreateInfoKHR rtpci = { VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR, &flags, 0, 3, stages, 3, groups, 1,
                                                NULL, NULL, NULL, VK_NULL_HANDLE, VK_NULL_HANDLE, 0 };
    VkPipeline pipeline;
    CHECK(pvkCreateRayTracingPipelinesKHR(c.device, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &rtpci, NULL, &pipeline));

    /* The shader binding table. The raygen record's data: the TLAS index (3), the output buffer's address at 8, and
     * the uniform data (mul 3, add 5) at 16. The miss record's: the miss buffer's index (1) at 4. The hit record's:
     * the uniform data (base 100). */
    uint32_t handleSize = rtProps.shaderGroupHandleSize;
    uint32_t stride = align_up(handleSize + 32, rtProps.shaderGroupHandleAlignment);
    uint32_t base = rtProps.shaderGroupBaseAlignment;
    uint8_t handles[3 * 64];
    CHECK(pvkGetRayTracingShaderGroupHandlesKHR(c.device, pipeline, 0, 3, 3 * handleSize, handles));
    struct dbuf sbt = dbuffer(4096, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR);
    uint32_t sbtStart = (uint32_t)(align_up((uint32_t)(sbt.address % 65536), base) - sbt.address % 65536);
    uint32_t rgenOffset = sbtStart, missOffset = sbtStart + align_up(stride, base), hitOffset = missOffset + align_up(stride, base);
    uint8_t *table = sbt.b.map;
    memcpy(table + rgenOffset, handles, handleSize);
    *(uint32_t *)(table + rgenOffset + handleSize) = 3;
    *(uint64_t *)(table + rgenOffset + handleSize + 8) = out.address;
    *(uint32_t *)(table + rgenOffset + handleSize + 16) = 3;
    *(uint32_t *)(table + rgenOffset + handleSize + 20) = 5;
    memcpy(table + missOffset, handles + handleSize, handleSize);
    *(uint32_t *)(table + missOffset + handleSize + 4) = 1;
    memcpy(table + hitOffset, handles + 2 * handleSize, handleSize);
    *(uint32_t *)(table + hitOffset + handleSize) = 100;
    VkStridedDeviceAddressRegionKHR rgenRegion = { sbt.address + rgenOffset, stride, stride };
    VkStridedDeviceAddressRegionKHR missRegion = { sbt.address + missOffset, stride, stride };
    VkStridedDeviceAddressRegionKHR hitRegion = { sbt.address + hitOffset, stride, stride };
    VkStridedDeviceAddressRegionKHR callableRegion = { 0 };

    cb = vkctx_begin(&c);
    VkBindHeapInfoEXT rbind = { VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT, NULL, { resources.address, 4096 }, 0, 0 };
    VkBindHeapInfoEXT sbind = { VK_STRUCTURE_TYPE_BIND_HEAP_INFO_EXT, NULL, { samplers.address, 4096 }, 0, 0 };
    pvkCmdBindResourceHeapEXT(cb, &rbind);
    pvkCmdBindSamplerHeapEXT(cb, &sbind);
    struct { uint32_t inIndex, pad; uint64_t tlas; } push = { 2, 0, tlasAddress };
    VkPushDataInfoEXT pdi = { VK_STRUCTURE_TYPE_PUSH_DATA_INFO_EXT, NULL, 0, { &push, sizeof(push) } };
    pvkCmdPushDataEXT(cb, &pdi);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, pipeline);
    pvkCmdTraceRaysKHR(cb, &rgenRegion, &missRegion, &hitRegion, &callableRegion, 3, 1, 1);
    vkctx_submit(&c, cb);

    const uint32_t *o = out.b.map;
    static const uint32_t expected[3][3] = { { 107, 7, 35 }, { 109, 9, 65 }, { 555, 99, 95 } };
    static const char *const names[3] = { "payload", "queried custom index", "mul * v + add" };
    char what[64];
    for (int i = 0; i < 3; i++)
    {
        for (int k = 0; k < 3; k++)
        {
            snprintf(what, sizeof(what), "launch %d %s", i, names[k]);
            EXPECT_EQ(what, o[i * 4 + k], expected[i][k]);
        }
        printf("launch %d: payload %u, queried %u, value %u\n", i, o[i * 4], o[i * 4 + 1], o[i * 4 + 2]);
    }
    printf(failures ? "FAIL (%d failures)\n" : "PASS (%d failures)\n", failures);
    return failures ? 1 : 0;
}
