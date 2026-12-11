/* GPU test: VK_EXT_memory_decompression. GDeflate pages of stored blocks (one block, and two with the first not
 * final), decompressed directly and through vkCmdDecompressMemoryIndirectCountEXT with a count below the maximum.
 * The pages are encoded here: each of the 32 lanes' bits, laid out in the order the decoder's refills take them.
 * (Compressed blocks are covered by the CTS's GDeflate data, dEQP-VK.memory.decompression.*.) */
#include "vkcommon.h"

#define USAGE (VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | \
               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT)
#define LANES 32
#define MAX_BITS (1u << 20)

static VkDeviceAddress address_of(struct vkctx *c, struct vkbuf *b)
{
    VkBufferDeviceAddressInfo info = { VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, NULL, b->buffer };
    return vkGetBufferDeviceAddress(c->device, &info);
}

/* Each lane's bits in the order it consumes them, and the collective steps (bits per lane) that consume them. */
/* Device-local, as decompression targets usually are: reading it back needs the decompression ordered before a copy. */
static struct vkbuf device_buffer(struct vkctx *c, VkDeviceSize size)
{
    struct vkbuf b = { 0 };
    b.size = size;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, USAGE, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    CHECK(vkCreateBuffer(c->device, &bci, NULL, &b.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c->device, b.buffer, &req);
    VkMemoryAllocateFlagsInfo flags = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, NULL, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &flags, req.size,
                                 vkctx_memory_type(c, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) };
    CHECK(vkAllocateMemory(c->device, &mai, NULL, &b.memory));
    CHECK(vkBindBufferMemory(c->device, b.buffer, b.memory, 0));
    return b;
}

struct encoder {
    uint8_t *bits[LANES];
    uint32_t count[LANES];
    uint32_t (*steps)[LANES];
    uint32_t step_count;
};

static void put(struct encoder *e, int lane, uint32_t value, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) e->bits[lane][e->count[lane]++] = (value >> i) & 1;
}

static uint32_t *new_step(struct encoder *e)
{
    uint32_t *s = e->steps[e->step_count++];
    memset(s, 0, sizeof(uint32_t) * LANES);
    return s;
}

/* A stored block: lane 0 reads the 3-bit header and 16-bit length, then byte k goes to lane k % 32. */
static void stored_block(struct encoder *e, const uint8_t *data, uint32_t size, int final)
{
    put(e, 0, final ? 1 : 0, 3);
    new_step(e)[0] = 3;
    put(e, 0, size, 16);
    new_step(e)[0] = 16;
    for (uint32_t at = 0; at < size; at += LANES) {
        uint32_t *s = new_step(e);
        for (int k = 0; k < LANES && at + k < size; k++) { put(e, k, data[at + k], 8); s[k] = 8; }
    }
}

static uint32_t lane_word(struct encoder *e, int lane, uint32_t index)
{
    uint32_t w = 0;
    for (uint32_t i = 0; i < 32; i++) {
        uint32_t b = index * 32 + i;
        if (b < e->count[lane]) w |= (uint32_t)e->bits[lane][b] << i;
    }
    return w;
}

/* Lays the lanes' words out as the decoder takes them: a word each to start, then, after each step, one for each lane
 * that consumed bits and holds fewer than 32, in lane order. Returns the page size in bytes. */
static uint32_t layout(struct encoder *e, uint8_t *page)
{
    uint32_t n = 0, next[LANES], cnt[LANES];
    for (int k = 0; k < LANES; k++) { uint32_t w = lane_word(e, k, 0); memcpy(page + 4 * n++, &w, 4); next[k] = 1; cnt[k] = 32; }
    for (uint32_t s = 0; s < e->step_count; s++) {
        for (int k = 0; k < LANES; k++) {
            if (!e->steps[s][k]) continue;
            cnt[k] -= e->steps[s][k];
            if (cnt[k] < 32) { uint32_t w = lane_word(e, k, next[k]++); memcpy(page + 4 * n++, &w, 4); cnt[k] += 32; }
        }
    }
    return 4 * n;
}

static uint32_t encode(const uint8_t *data, uint32_t size, uint32_t split, uint8_t *page)
{
    struct encoder e;
    memset(&e, 0, sizeof(e));
    for (int k = 0; k < LANES; k++) e.bits[k] = calloc(MAX_BITS / LANES + 64, 1);
    e.steps = calloc(size / LANES + 16, sizeof(*e.steps));
    if (split && split < size) {
        stored_block(&e, data, split, 0);
        stored_block(&e, data + split, size - split, 1);
    } else {
        stored_block(&e, data, size, 1);
    }
    uint32_t n = layout(&e, page);
    for (int k = 0; k < LANES; k++) free(e.bits[k]);
    free(e.steps);
    return n;
}

int main(void)
{
    struct vkctx c;
    VkPhysicalDeviceMemoryDecompressionFeaturesEXT md = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_DECOMPRESSION_FEATURES_EXT };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &md };
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13 };
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v12 };
    md.memoryDecompression = VK_TRUE;
    v12.bufferDeviceAddress = VK_TRUE;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_EXT_memory_decompression" };
    vkctx_init(&c, &f2, de, 2);

    VkPhysicalDeviceMemoryDecompressionPropertiesEXT props = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_DECOMPRESSION_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &props };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    EXPECT_EQ("decompressionMethods", props.decompressionMethods, VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_EXT);

    PFN_vkCmdDecompressMemoryEXT decompress = (PFN_vkCmdDecompressMemoryEXT)vkGetDeviceProcAddr(c.device, "vkCmdDecompressMemoryEXT");
    PFN_vkCmdDecompressMemoryIndirectCountEXT decompressIndirect =
        (PFN_vkCmdDecompressMemoryIndirectCountEXT)vkGetDeviceProcAddr(c.device, "vkCmdDecompressMemoryIndirectCountEXT");
    if (!decompress || !decompressIndirect) {
        printf("FAIL: missing decompression entry points\n");
        return 1;
    }

    /* Three pages: small, split into two blocks, and the largest a stored block holds. */
    enum { PAGES = 3 };
    const uint32_t sizes[PAGES] = { 100, 40000, 65535 };
    const uint32_t splits[PAGES] = { 0, 12345, 0 };
    struct vkbuf src = vkctx_buffer(&c, PAGES * 70000, USAGE);
    struct vkbuf dst = device_buffer(&c, 2 * PAGES * 65536);
    struct vkbuf out = vkctx_buffer(&c, 2 * PAGES * 65536, USAGE);
    struct vkbuf ind = vkctx_buffer(&c, 4096, USAGE);
    uint8_t *data[PAGES];
    VkDecompressMemoryRegionEXT regions[PAGES];
    uint32_t at = 0;
    for (int p = 0; p < PAGES; p++) {
        data[p] = malloc(sizes[p]);
        for (uint32_t i = 0; i < sizes[p]; i++) data[p][i] = (uint8_t)(i * 7 + p * 31 + (i >> 8));
        uint32_t n = encode(data[p], sizes[p], splits[p], (uint8_t *)src.map + at);
        regions[p].srcAddress = address_of(&c, &src) + at;
        regions[p].compressedSize = n;
        regions[p].decompressedSize = sizes[p];
        at += (n + 15) & ~15u;
    }

    /* Direct into the first half; indirect into the second, 48-byte stride, count 2 of 3. */
    for (int p = 0; p < PAGES; p++) {
        regions[p].dstAddress = address_of(&c, &dst) + p * 65536;
        VkDecompressMemoryRegionEXT r = regions[p];
        r.dstAddress += PAGES * 65536;
        memcpy((uint8_t *)ind.map + 64 + p * 48, &r, sizeof(r));
    }
    *(uint32_t *)ind.map = 2;

    VkCommandBuffer cb = vkctx_begin(&c);
    /* A fill first, as the CTS does: the decompression follows another command's compute encoding. */
    vkCmdFillBuffer(cb, dst.buffer, 0, VK_WHOLE_SIZE, 0xEEEEEEEEu);
    VkMemoryBarrier2 fill_barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, NULL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                      VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT };
    VkDependencyInfo fill_dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 1, &fill_barrier, 0, NULL, 0, NULL };
    vkCmdPipelineBarrier2(cb, &fill_dep);
    VkDecompressMemoryInfoEXT info = { VK_STRUCTURE_TYPE_DECOMPRESS_MEMORY_INFO_EXT, NULL, VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_EXT,
                                       PAGES, regions };
    decompress(cb, &info);
    decompressIndirect(cb, VK_MEMORY_DECOMPRESSION_METHOD_GDEFLATE_1_0_BIT_EXT, address_of(&c, &ind) + 64, address_of(&c, &ind), PAGES, 48);
    VkMemoryBarrier2 copy_barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, NULL, VK_PIPELINE_STAGE_2_MEMORY_DECOMPRESSION_BIT_EXT,
                                      VK_ACCESS_2_MEMORY_DECOMPRESSION_WRITE_BIT_EXT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT };
    VkDependencyInfo copy_dep = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 1, &copy_barrier, 0, NULL, 0, NULL };
    vkCmdPipelineBarrier2(cb, &copy_dep);
    VkBufferCopy whole = { 0, 0, 2 * PAGES * 65536 };
    vkCmdCopyBuffer(cb, dst.buffer, out.buffer, 1, &whole);
    vkctx_submit(&c, cb);

    char name[96];
    for (int half = 0; half < 2; half++) {
        for (int p = 0; p < PAGES; p++) {
            const uint8_t *got = (const uint8_t *)out.map + (half * PAGES + p) * 65536;
            int ran = !half || p < 2;
            uint32_t bad = 0;
            for (uint32_t i = 0; i < 65536; i++) {
                uint8_t want = (ran && i < sizes[p]) ? data[p][i] : 0xEE;
                if (got[i] != want) { bad++; if (bad == 1) printf("%s page %d: byte %u is 0x%02x, want 0x%02x\n", half ? "indirect" : "direct", p, i, got[i], want); }
            }
            snprintf(name, sizeof(name), "%s page %d (%u bytes) mismatches", half ? "indirect" : "direct", p, sizes[p]);
            EXPECT_EQ(name, bad, 0);
        }
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
