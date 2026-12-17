/* GPU test: a program that asks for pipeline statistics queries, which Apple GPUs don't have, still gets its device
 * (Quake II RTX asks for them and never makes one), without them: making such a query pool fails, timestamps work.
 * Another feature the GPU lacks (shaderFloat64) still fails the device. */
#include "vkcommon.h"

static VkResult make_device(VkPhysicalDevice physical, const void *chain, const VkPhysicalDeviceFeatures *features, VkDevice *device)
{
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, chain, 0, 1, &qci, 0, NULL, 0, NULL, features };
    return vkCreateDevice(physical, &dci, NULL, device);
}

static void check_queries(VkDevice device)
{
    VkQueryPoolCreateInfo stats = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_PIPELINE_STATISTICS, 1,
                                    VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_VERTICES_BIT };
    VkQueryPoolCreateInfo times = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, 2, 0 };
    VkQueryPool pool = VK_NULL_HANDLE;
    VkResult r = vkCreateQueryPool(device, &stats, NULL, &pool);
    if (r == VK_SUCCESS) { printf("  a pipeline statistics query pool was made\n"); failures++; vkDestroyQueryPool(device, pool, NULL); }
    EXPECT_EQ("timestamp query pool", vkCreateQueryPool(device, &times, NULL, &pool), VK_SUCCESS);
    vkDestroyQueryPool(device, pool, NULL);
}

int main(void)
{
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "mvktest", 1, "mvktest", 1, VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL };
    VkInstance instance;
    CHECK(vkCreateInstance(&ici, NULL, &instance));
    VkPhysicalDevice physical;
    uint32_t n = 1;
    CHECK(vkEnumeratePhysicalDevices(instance, &n, &physical));
    VkPhysicalDeviceFeatures available;
    vkGetPhysicalDeviceFeatures(physical, &available);
    if (available.pipelineStatisticsQuery) { printf("PASS (this GPU has pipeline statistics queries)\n"); return 0; }

    /* Quake II RTX's core features, through VkPhysicalDeviceFeatures2 */
    VkPhysicalDeviceFeatures q2 = { 0 };
    q2.robustBufferAccess = q2.fullDrawIndexUint32 = q2.imageCubeArray = q2.independentBlend = q2.samplerAnisotropy = VK_TRUE;
    q2.pipelineStatisticsQuery = q2.shaderStorageImageExtendedFormats = VK_TRUE;
    q2.shaderUniformBufferArrayDynamicIndexing = q2.shaderSampledImageArrayDynamicIndexing = VK_TRUE;
    q2.shaderStorageBufferArrayDynamicIndexing = q2.shaderStorageImageArrayDynamicIndexing = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, NULL, q2 };
    VkDevice device;
    VkResult r = make_device(physical, &f2, NULL, &device);
    printf("  features2 with pipeline statistics: %d\n", r);
    EXPECT_EQ("device through VkPhysicalDeviceFeatures2", r, VK_SUCCESS);
    if (r == VK_SUCCESS) { check_queries(device); vkDestroyDevice(device, NULL); }

    /* the same through pEnabledFeatures */
    r = make_device(physical, NULL, &q2, &device);
    printf("  pEnabledFeatures with pipeline statistics: %d\n", r);
    EXPECT_EQ("device through pEnabledFeatures", r, VK_SUCCESS);
    if (r == VK_SUCCESS) { check_queries(device); vkDestroyDevice(device, NULL); }

    /* a feature the GPU lacks still fails the device */
    if (!available.shaderFloat64)
    {
        VkPhysicalDeviceFeatures f64 = q2;
        f64.shaderFloat64 = VK_TRUE;
        r = make_device(physical, NULL, &f64, &device);
        printf("  with shaderFloat64 as well: %d\n", r);
        EXPECT_EQ("device with shaderFloat64", r, VK_ERROR_FEATURE_NOT_PRESENT);
        if (r == VK_SUCCESS) vkDestroyDevice(device, NULL);
    }
    vkDestroyInstance(instance, NULL);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
