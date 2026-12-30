/* GPU test: memory that a program allocates, writes and frees without submitting anything meanwhile, as a loading screen
 * does, goes back to the system: Metal keeps what leaves a residency set until the set is committed. */
#include "vkcommon.h"
#include "footprint.h"

#define ROUNDS 128
#define SIZE (16u << 20)

int main(void)
{
    struct vkctx c;
    vkctx_init(&c, NULL, NULL, 0);
    /* One submission first, so that what a queue makes for itself is there. */
    struct vkbuf b = vkctx_buffer(&c, 4096, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandBuffer cb = vkctx_begin(&c);
    vkCmdFillBuffer(cb, b.buffer, 0, 4096, 1);
    vkctx_submit(&c, cb);

    double before = footprint_mb(), most = 0;
    for (uint32_t i = 0; i < ROUNDS; i++)
    {
        struct vkbuf t = vkctx_buffer(&c, SIZE, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        memset(t.map, (int)i, SIZE);
        double now = footprint_mb() - before;
        if (now > most) most = now;
        vkDestroyBuffer(c.device, t.buffer, NULL);
        vkFreeMemory(c.device, t.memory, NULL);
    }
    double after = footprint_mb() - before;
    /* The set is committed for every 128 MB. */
    EXPECT_EQ("the freed memory went", most < 400 && after < 200, 1);
    printf("%u MB freed in turn: %.0f MB at most, %.0f MB left\n", ROUNDS * (SIZE >> 20), most, after);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
