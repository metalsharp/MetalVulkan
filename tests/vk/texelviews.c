/* GPU test: texel buffer views made and destroyed on a thread of the app's, in more formats than a few, leave no memory
 * behind. Such a thread has no autorelease pool, so what MoltenVK leaves to one stays until the thread ends. */
#include "vkcommon.h"
#include "footprint.h"
#include <pthread.h>

#define VIEWS 100000

static struct vkctx c;
static double grown;

static void *views(void *arg)
{
    static const VkFormat formats[] = { VK_FORMAT_R8_UNORM, VK_FORMAT_R8_UINT, VK_FORMAT_R16_UINT, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R32_UINT,
        VK_FORMAT_R32_SFLOAT, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_UINT };
    const uint32_t count = sizeof(formats) / sizeof(formats[0]);
    struct vkbuf b = vkctx_buffer(&c, 65536, VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT);
    PFN_vkGetImageViewHandleNVX handle_of = (PFN_vkGetImageViewHandleNVX)vkGetDeviceProcAddr(c.device, "vkGetImageViewHandleNVX");
    if (!handle_of) { printf("FAIL: no vkGetImageViewHandleNVX\n"); exit(1); }
    double before = 0;
    for (uint32_t i = 0; i < VIEWS; i++)
    {
        if (i == VIEWS / 10) before = footprint_mb();	/* what is kept once is there by now */
        VkBufferViewCreateInfo vci = { VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, NULL, 0, b.buffer, formats[i % count], 0, 256 + 256 * (i % 7) };
        VkBufferView v;
        CHECK(vkCreateBufferView(c.device, &vci, NULL, &v));
        /* What a descriptor of the view holds: VKD3D-Proton asks for it this way for converted shaders. */
        VkImageViewHandleInfoNVX info = { VK_STRUCTURE_TYPE_IMAGE_VIEW_HANDLE_INFO_NVX, NULL, (VkImageView)(uintptr_t)v,
                                          VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, VK_NULL_HANDLE };
        if (!handle_of(c.device, &info)) failures++;
        vkDestroyBufferView(c.device, v, NULL);
    }
    grown = footprint_mb() - before;
    return NULL;
}

int main(void)
{
    static const char *const de[] = { VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME };
    vkctx_init(&c, NULL, de, 1);
    pthread_t thread;
    pthread_create(&thread, NULL, views, NULL);
    pthread_join(thread, NULL);
    EXPECT_EQ("the views' memory went", grown < 8, 1);
    printf("%.1f MB left by %u texel buffer views\n", grown, VIEWS * 9 / 10);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
