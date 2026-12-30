/* GPU test: the extensions of a layer that isn't there. Vulkan has VK_ERROR_LAYER_NOT_PRESENT for it, and an app that
 * asks for a layer's extensions before it knows whether the layer is installed must get that, not a crash. */
#include "vkcommon.h"

int main(void)
{
    static const char *const unknown[] = { "VK_LAYER_KHRONOS_validation", "VK_LAYER_METALSHARP_no_such_layer", "" };
    uint32_t count = 0;
    CHECK(vkEnumerateInstanceExtensionProperties(NULL, &count, NULL));
    EXPECT_EQ("instance extensions without a layer", count > 0, 1);
    struct vkctx c;
    vkctx_init(&c, NULL, NULL, 0);
    count = 0;
    CHECK(vkEnumerateDeviceExtensionProperties(c.physical, NULL, &count, NULL));
    EXPECT_EQ("device extensions without a layer", count > 0, 1);
    for (int i = 0; i < 3; i++)
    {
        char what[96];
        count = 0;
        snprintf(what, sizeof(what), "instance extensions of \"%s\"", unknown[i]);
        EXPECT_EQ(what, vkEnumerateInstanceExtensionProperties(unknown[i], &count, NULL), VK_ERROR_LAYER_NOT_PRESENT);
        snprintf(what, sizeof(what), "device extensions of \"%s\"", unknown[i]);
        EXPECT_EQ(what, vkEnumerateDeviceExtensionProperties(c.physical, unknown[i], &count, NULL), VK_ERROR_LAYER_NOT_PRESENT);
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
