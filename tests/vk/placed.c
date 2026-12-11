/* GPU test: VK_EXT_map_memory_placed. Memory mapped at an address the application reserved shares its pages with
 * the GPU's view of it: the host writes there and the GPU copies them, the GPU fills it and the host reads it there.
 * A range of the memory can be placed too, and unmapping with VK_MEMORY_UNMAP_RESERVE_BIT_EXT leaves the range
 * reserved, so the memory can be placed there again. */
#include "vkcommon.h"
#include <sys/mman.h>

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    struct vkctx c;
    VkPhysicalDeviceMapMemoryPlacedFeaturesEXT placed = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_FEATURES_EXT };
    VkPhysicalDeviceVulkan14Features v14 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_4_FEATURES, &placed };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v14 };
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_map_memory2", "VK_EXT_map_memory_placed" };
    placed.memoryMapPlaced = placed.memoryMapRangePlaced = placed.memoryUnmapReserve = VK_TRUE;
    vkctx_init(&c, &f2, de, 3);

    VkPhysicalDeviceMapMemoryPlacedPropertiesEXT props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &props };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    size_t align = (size_t)props.minPlacedMemoryMapAlignment;
    EXPECT_EQ("alignment is a power of two", align && !(align & (align - 1)), 1);

    PFN_vkMapMemory2KHR mapMemory2 = (PFN_vkMapMemory2KHR)vkGetDeviceProcAddr(c.device, "vkMapMemory2KHR");
    PFN_vkUnmapMemory2KHR unmapMemory2 = (PFN_vkUnmapMemory2KHR)vkGetDeviceProcAddr(c.device, "vkUnmapMemory2KHR");

    /* Memory of four alignment units, bound to a buffer. */
    size_t size = 4 * align;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size,
                               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE };
    VkBuffer buffer;
    CHECK(vkCreateBuffer(c.device, &bci, NULL, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c.device, buffer, &req);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size,
                                 vkctx_memory_type(&c, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    VkDeviceMemory memory;
    CHECK(vkAllocateMemory(c.device, &mai, NULL, &memory));
    CHECK(vkBindBufferMemory(c.device, buffer, memory, 0));
    struct vkbuf out = vkctx_buffer(&c, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);

    /* A reservation with a guard unit on either side. */
    size_t reserve = size + 2 * align;
    uint8_t *base = mmap(NULL, reserve + align, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (base == MAP_FAILED) { perror("mmap"); return 2; }
    uint8_t *where = (uint8_t *)(((uintptr_t)base + align - 1) & ~(uintptr_t)(align - 1)) + align;

    /* The whole memory, placed. */
    VkMemoryMapPlacedInfoEXT pi = { VK_STRUCTURE_TYPE_MEMORY_MAP_PLACED_INFO_EXT, NULL, where };
    VkMemoryMapInfoKHR mi = { VK_STRUCTURE_TYPE_MEMORY_MAP_INFO_KHR, &pi, VK_MEMORY_MAP_PLACED_BIT_EXT, memory, 0, VK_WHOLE_SIZE };
    void *ptr = NULL;
    CHECK(mapMemory2(c.device, &mi, &ptr));
    EXPECT_EQ("placed at the address given", (uintptr_t)ptr, (uintptr_t)where);
    uint32_t *words = ptr;
    for (size_t i = 0; i < size / 4; i++)
        words[i] = 0xabc00000u + (uint32_t)i;
    VkCommandBuffer cb = vkctx_begin(&c);
    VkBufferCopy copy = { 0, 0, size };
    vkCmdCopyBuffer(cb, buffer, out.buffer, 1, &copy);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkCmdFillBuffer(cb, buffer, align, align, 0x5a5a5a5au);
    vkctx_submit(&c, cb);
    const uint32_t *copied = out.map;
    int mismatches = 0;
    for (size_t i = 0; i < size / 4; i++)
        mismatches += copied[i] != 0xabc00000u + (uint32_t)i;
    EXPECT_EQ("GPU read the host's writes through the placed mapping", mismatches, 0);
    mismatches = 0;
    for (size_t i = 0; i < size / 4; i++) {
        uint32_t want = (i >= align / 4 && i < 2 * align / 4) ? 0x5a5a5a5au : 0xabc00000u + (uint32_t)i;
        mismatches += words[i] != want;
    }
    EXPECT_EQ("host reads the GPU's fill through the placed mapping", mismatches, 0);

    /* Unmap, keeping the range reserved. */
    VkMemoryUnmapInfoKHR ui = { VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO_KHR, NULL, VK_MEMORY_UNMAP_RESERVE_BIT_EXT, memory };
    CHECK(unmapMemory2(c.device, &ui));
    void *probe = mmap(where, align, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    EXPECT_EQ("range is still taken after unmap with reserve", probe != where, 1);
    if (probe != MAP_FAILED && probe != where)
        munmap(probe, align);

    /* A range of the memory, from its second unit, placed again in the reservation. */
    mi.offset = align;
    mi.size = 2 * align;
    CHECK(mapMemory2(c.device, &mi, &ptr));
    EXPECT_EQ("range placed at the address given", (uintptr_t)ptr, (uintptr_t)where);
    EXPECT_EQ("range starts at its offset", ((uint32_t *)ptr)[0], 0x5a5a5a5au);
    EXPECT_EQ("range continues past the fill", ((uint32_t *)ptr)[align / 4], 0xabc00000u + (uint32_t)(2 * align / 4));
    ui.flags = 0;
    CHECK(unmapMemory2(c.device, &ui));

    /* Without placement, mapping still works. */
    CHECK(vkMapMemory(c.device, memory, 0, VK_WHOLE_SIZE, 0, &ptr));
    EXPECT_EQ("plain map sees the same memory", ((uint32_t *)ptr)[1], 0xabc00001u);
    vkUnmapMemory(c.device, memory);

    vkDestroyBuffer(c.device, buffer, NULL);
    vkFreeMemory(c.device, memory, NULL);
    munmap(base, reserve + align);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
