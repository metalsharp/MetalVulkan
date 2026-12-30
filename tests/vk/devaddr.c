/* GPU test: VK_KHR_device_address_commands. Fills, updates and copies memory by device address, with a range barrier
 * between, dispatches with arguments read from an address, and copies an image to and from addresses. With
 * VK_AMD_buffer_marker, writes a marker to an address. */
#include "vkcommon.h"

#define ADDR_USAGE (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | \
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)

static VkDeviceAddress address_of(struct vkctx *c, struct vkbuf *b)
{
    VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b->buffer };
    return vkGetBufferDeviceAddress(c->device, &info);
}

static void range_barrier(VkCommandBuffer cb, VkDeviceAddress address, VkDeviceSize size)
{
    VkMemoryRangeBarrierKHR rb = { VK_STRUCTURE_TYPE_MEMORY_RANGE_BARRIER_KHR };
    rb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    rb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    rb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    rb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    rb.srcQueueFamilyIndex = rb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    rb.addressRange = (VkDeviceAddressRangeKHR){ address, size };
    VkMemoryRangeBarriersInfoKHR rbi = { VK_STRUCTURE_TYPE_MEMORY_RANGE_BARRIERS_INFO_KHR, NULL, 1, &rb };
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, &rbi };
    vkCmdPipelineBarrier2(cb, &di);
}

int main(int argc, char **argv)
{
    const char *spv = argc > 1 ? argv[1] : "devaddr_comp.spv";
    struct vkctx c;
    VkPhysicalDeviceDeviceAddressCommandsFeaturesKHR dac = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_ADDRESS_COMMANDS_FEATURES_KHR };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &dac };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13 };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };

    /* The feature, asked of the physical device before the device is made. */
    {
        VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "mvktest", 1, "mvktest", 1, VK_API_VERSION_1_3 };
        VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app };
        VkInstance inst;
        CHECK(vkCreateInstance(&ici, NULL, &inst));
        uint32_t n = 1;
        VkPhysicalDevice pd;
        CHECK(vkEnumeratePhysicalDevices(inst, &n, &pd));
        VkPhysicalDeviceDeviceAddressCommandsFeaturesKHR q = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_ADDRESS_COMMANDS_FEATURES_KHR };
        VkPhysicalDeviceFeatures2 qf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q };
        vkGetPhysicalDeviceFeatures2(pd, &qf);
        EXPECT_EQ("deviceAddressCommands", q.deviceAddressCommands, VK_TRUE);
        vkDestroyInstance(inst, NULL);
    }
    dac.deviceAddressCommands = VK_TRUE;
    v12.bufferDeviceAddress = VK_TRUE;
    v13.synchronization2 = VK_TRUE;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_device_address_commands", "VK_AMD_buffer_marker" };
    vkctx_init(&c, &f2, de, 3);

    PFN_vkCmdFillMemoryKHR fillMemory = (PFN_vkCmdFillMemoryKHR)vkGetDeviceProcAddr(c.device, "vkCmdFillMemoryKHR");
    PFN_vkCmdUpdateMemoryKHR updateMemory = (PFN_vkCmdUpdateMemoryKHR)vkGetDeviceProcAddr(c.device, "vkCmdUpdateMemoryKHR");
    PFN_vkCmdCopyMemoryKHR copyMemory = (PFN_vkCmdCopyMemoryKHR)vkGetDeviceProcAddr(c.device, "vkCmdCopyMemoryKHR");
    PFN_vkCmdDispatchIndirect2KHR dispatchIndirect = (PFN_vkCmdDispatchIndirect2KHR)vkGetDeviceProcAddr(c.device, "vkCmdDispatchIndirect2KHR");
    PFN_vkCmdCopyMemoryToImageKHR copyToImage = (PFN_vkCmdCopyMemoryToImageKHR)vkGetDeviceProcAddr(c.device, "vkCmdCopyMemoryToImageKHR");
    PFN_vkCmdCopyImageToMemoryKHR copyFromImage = (PFN_vkCmdCopyImageToMemoryKHR)vkGetDeviceProcAddr(c.device, "vkCmdCopyImageToMemoryKHR");
    PFN_vkCmdWriteMarkerToMemoryAMD writeMarker = (PFN_vkCmdWriteMarkerToMemoryAMD)vkGetDeviceProcAddr(c.device, "vkCmdWriteMarkerToMemoryAMD");
    if (!fillMemory || !updateMemory || !copyMemory || !dispatchIndirect || !copyToImage || !copyFromImage || !writeMarker)
    {
        printf("FAIL: missing entry points\n");
        return 1;
    }

    struct vkbuf a = vkctx_buffer(&c, 4096, ADDR_USAGE);
    struct vkbuf b = vkctx_buffer(&c, 4096, ADDR_USAGE);
    struct vkbuf args = vkctx_buffer(&c, 256, ADDR_USAGE);
    struct vkbuf counter = vkctx_buffer(&c, 256, ADDR_USAGE);
    memset(a.map, 0, 4096);
    memset(b.map, 0, 4096);
    memset(counter.map, 0, 256);
    uint32_t *argv32 = args.map;
    argv32[4] = 3; argv32[5] = 2; argv32[6] = 2; /* at offset 16 */
    VkDeviceAddress aa = address_of(&c, &a), ba = address_of(&c, &b), argsa = address_of(&c, &args);

    /* Compute: each workgroup adds one to the counter. */
    VkDescriptorSetLayoutBinding dlb = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 1, &dlb };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl, 0, NULL };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    cpi.stage = (VkPipelineShaderStageCreateInfo){ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT,
                                                   vkctx_shader(&c, spv), "main", NULL };
    cpi.layout = pl;
    VkPipeline pipe;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &pipe));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dsa = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
    VkDescriptorSet set;
    CHECK(vkAllocateDescriptorSets(c.device, &dsa, &set));
    VkDescriptorBufferInfo bi = { counter.buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi, NULL };
    vkUpdateDescriptorSets(c.device, 1, &w, 0, NULL);

    /* An RGBA8 image, 4x4, through addresses both ways. */
    struct vkimg img = vkctx_image(&c, VK_FORMAT_R8G8B8A8_UNORM, 4, 4, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    uint32_t *pa = a.map;
    for (uint32_t i = 0; i < 16; i++)
        pa[512 + i] = 0x01020304u * (i + 1); /* a + 2048 */

    VkCommandBuffer cb = vkctx_begin(&c);
    VkDeviceAddressRangeKHR fill = { aa + 16, 64 };
    fillMemory(cb, &fill, 0, 0xdeadbeefu);
    uint32_t words[4] = { 1, 2, 3, 4 };
    VkDeviceAddressRangeKHR update = { aa + 128, sizeof(words) };
    updateMemory(cb, &update, 0, sizeof(words), words);
    range_barrier(cb, aa, 4096);
    VkDeviceMemoryCopyKHR region = { VK_STRUCTURE_TYPE_DEVICE_MEMORY_COPY_KHR, NULL, { aa + 16, 128 }, 0, { ba + 32, 128 }, 0 };
    VkCopyDeviceMemoryInfoKHR copy = { VK_STRUCTURE_TYPE_COPY_DEVICE_MEMORY_INFO_KHR, NULL, 1, &region };
    copyMemory(cb, &copy);

    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
    VkDispatchIndirect2InfoKHR dii = { VK_STRUCTURE_TYPE_DISPATCH_INDIRECT_2_INFO_KHR, NULL, { argsa + 16, 12 }, 0 };
    dispatchIndirect(cb, &dii);

    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkDeviceMemoryImageCopyKHR ir = { VK_STRUCTURE_TYPE_DEVICE_MEMORY_IMAGE_COPY_KHR };
    ir.addressRange = (VkDeviceAddressRangeKHR){ aa + 2048, 64 };
    ir.imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ir.imageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ir.imageExtent = (VkExtent3D){ 4, 4, 1 };
    VkCopyDeviceMemoryImageInfoKHR toImage = { VK_STRUCTURE_TYPE_COPY_DEVICE_MEMORY_IMAGE_INFO_KHR, NULL, img.image, 1, &ir };
    copyToImage(cb, &toImage);
    vkctx_barrier(cb, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    ir.addressRange = (VkDeviceAddressRangeKHR){ ba + 3072, 64 };
    ir.imageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    copyFromImage(cb, &toImage);
    VkMemoryMarkerInfoAMD marker = { VK_STRUCTURE_TYPE_MEMORY_MARKER_INFO_AMD, NULL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, { ba + 256, 4 }, 0, 0x4d41524bu };
    writeMarker(cb, &marker);
    vkctx_submit(&c, cb);

    const uint32_t *pb = b.map;
    for (uint32_t i = 0; i < 32; i++)
    {
        char what[48];
        uint32_t byte = 16 + i * 4; /* the source byte in a */
        uint32_t want = byte < 80 ? 0xdeadbeefu : (byte >= 128 && byte < 144 ? words[(byte - 128) / 4] : 0);
        snprintf(what, sizeof(what), "copied word %u", i);
        EXPECT_EQ(what, pb[8 + i], want);
    }
    EXPECT_EQ("word before the copy", pb[7], 0);
    EXPECT_EQ("word after the copy", pb[40], 0);
    EXPECT_EQ("marker", pb[64], 0x4d41524bu);
    EXPECT_EQ("word after the marker", pb[65], 0);
    EXPECT_EQ("workgroups dispatched", ((uint32_t *)counter.map)[0], 12);
    for (uint32_t i = 0; i < 16; i++)
    {
        char what[48];
        snprintf(what, sizeof(what), "image texel %u", i);
        EXPECT_EQ(what, pb[768 + i], 0x01020304u * (i + 1));
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
