/* GPU test: VK_KHR_copy_memory_indirect. One vkCmdCopyMemoryIndirectKHR call whose copies are read from GPU memory,
 * with a stride larger than the command: 16-byte aligned, 4-byte aligned, byte-unaligned and a large copy, across two
 * buffers, and an empty one. Bytes outside the copies must be left alone. */
#include "vkcommon.h"

#define USAGE (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | \
               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)
#define SIZE (1u << 20)
#define STRIDE 32

static VkDeviceAddress address_of(struct vkctx *c, struct vkbuf *b)
{
    VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b->buffer };
    return vkGetBufferDeviceAddress(c->device, &info);
}

struct copy { uint32_t src, dst, size; };

int main(void)
{
    struct vkctx c;
    VkPhysicalDeviceCopyMemoryIndirectFeaturesKHR cmi = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COPY_MEMORY_INDIRECT_FEATURES_KHR };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &cmi };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    cmi.indirectMemoryCopy = VK_TRUE;
    v12.bufferDeviceAddress = VK_TRUE;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_copy_memory_indirect" };
    vkctx_init(&c, &f2, de, 2);

    PFN_vkCmdCopyMemoryIndirectKHR copyIndirect =
        (PFN_vkCmdCopyMemoryIndirectKHR)vkGetDeviceProcAddr(c.device, "vkCmdCopyMemoryIndirectKHR");
    if (!copyIndirect)
    {
        printf("FAIL: missing vkCmdCopyMemoryIndirectKHR\n");
        return 1;
    }

    struct vkbuf src = vkctx_buffer(&c, SIZE, USAGE);
    struct vkbuf dst = vkctx_buffer(&c, SIZE, USAGE);
    struct vkbuf cmds = vkctx_buffer(&c, 4096, USAGE);
    uint8_t *ps = src.map, *pd = dst.map;
    for (uint32_t i = 0; i < SIZE; i++)
        ps[i] = (uint8_t)(i * 7 + (i >> 8) * 13 + 1);
    memset(pd, 0xcd, SIZE);

    /* Copies within src to dst, plus one within dst (a region the others don't touch). */
    static const struct copy copies[] = {
        { 0, 64, 256 },              /* 16-byte aligned */
        { 1024, 2052, 100 },         /* 4-byte aligned */
        { 4099, 8193, 77 },          /* unaligned */
        { 65536, 131072, 600000 },   /* large */
        { 9000, 9000, 0 },           /* empty */
    };
    const uint32_t n = sizeof(copies) / sizeof(copies[0]);
    VkDeviceAddress sa = address_of(&c, &src), da = address_of(&c, &dst), ca = address_of(&c, &cmds);
    memset(cmds.map, 0xee, 4096);
    for (uint32_t i = 0; i < n; i++)
    {
        /* Commands are only 4-byte aligned: start them at 4 past a multiple of 8. */
        VkCopyMemoryIndirectCommandKHR cmd = { sa + copies[i].src, da + copies[i].dst, copies[i].size };
        memcpy((uint8_t *)cmds.map + 4 + i * STRIDE, &cmd, sizeof(cmd));
    }

    VkCommandBuffer cb = vkctx_begin(&c);
    VkStridedDeviceAddressRangeKHR range = { ca + 4, (VkDeviceSize)n * STRIDE, STRIDE };
    VkCopyMemoryIndirectInfoKHR info = { VK_STRUCTURE_TYPE_COPY_MEMORY_INDIRECT_INFO_KHR };
    info.srcCopyFlags = 0;
    info.dstCopyFlags = 0;
    info.copyCount = n;
    info.copyAddressRange = range;
    copyIndirect(cb, &info);
    vkctx_submit(&c, cb);

    /* What dst should hold. */
    uint8_t *want = malloc(SIZE);
    memset(want, 0xcd, SIZE);
    for (uint32_t i = 0; i < n; i++)
        memcpy(want + copies[i].dst, ps + copies[i].src, copies[i].size);
    uint32_t bad = 0, first = 0;
    for (uint32_t i = 0; i < SIZE; i++)
        if (pd[i] != want[i])
        {
            if (!bad)
                first = i;
            bad++;
        }
    if (bad)
    {
        printf("  %u wrong bytes, the first at %u: %#x, expected %#x\n", bad, first, pd[first], want[first]);
        failures++;
    }
    free(want);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
