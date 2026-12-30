/* A stand-in for Wine's win32u.so, for tests/openorder/run.sh: it opens a Vulkan driver once and keeps its functions in
 * static variables, as Wine 11's and 12's do, with an instance of its own for listing the GPUs. */
#include <dlfcn.h>
#include <vulkan/vulkan.h>
#include "win32u.h"

static PFN_vkGetInstanceProcAddr p_vkGetInstanceProcAddr;
static PFN_vkGetDeviceProcAddr p_vkGetDeviceProcAddr;
static PFN_vkCreateInstance p_vkCreateInstance;
static PFN_vkEnumerateInstanceExtensionProperties p_vkEnumerateInstanceExtensionProperties;
PFN_vkQueueSubmit p_vkQueueSubmit;   /* what an older Wine keeps besides */

int win32u_open(const char *driver, int older_wine)
{
    void *handle = dlopen(driver, RTLD_NOW);
    if (!handle) return 0;
    p_vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(handle, "vkGetInstanceProcAddr");
    p_vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)dlsym(handle, "vkGetDeviceProcAddr");
    p_vkCreateInstance = (PFN_vkCreateInstance)p_vkGetInstanceProcAddr(NULL, "vkCreateInstance");
    p_vkEnumerateInstanceExtensionProperties = (PFN_vkEnumerateInstanceExtensionProperties)
        p_vkGetInstanceProcAddr(NULL, "vkEnumerateInstanceExtensionProperties");
    if (older_wine) p_vkQueueSubmit = (PFN_vkQueueSubmit)dlsym(handle, "vkQueueSubmit");
    return 1;
}

VkResult win32u_create_instance(struct instance *instance)
{
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_1 };
    VkInstanceCreateInfo info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app };
    uint32_t count = 0;
    VkResult res;

    if ((res = p_vkEnumerateInstanceExtensionProperties(NULL, &count, NULL))) return res;
    if ((res = p_vkCreateInstance(&info, NULL, &instance->host))) return res;
#define F(name) instance->name = (PFN_##name)p_vkGetInstanceProcAddr(instance->host, #name);
    INSTANCE_FUNCTIONS
#undef F
    return VK_SUCCESS;
}

int win32u_finds_properties2(void)
{
    const char *extension = VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME;
    VkInstanceCreateInfo info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .enabledExtensionCount = 1,
                                  .ppEnabledExtensionNames = &extension };
    VkPhysicalDeviceProperties2 properties = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
    PFN_vkGetPhysicalDeviceProperties2 properties2;
    PFN_vkEnumeratePhysicalDevices devices;
    VkPhysicalDevice device;
    VkInstance instance;
    uint32_t count = 1;

    if (p_vkCreateInstance(&info, NULL, &instance)) return 0;
    properties2 = (PFN_vkGetPhysicalDeviceProperties2)p_vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2");
    devices = (PFN_vkEnumeratePhysicalDevices)p_vkGetInstanceProcAddr(instance, "vkEnumeratePhysicalDevices");
    if (properties2 && devices(instance, &count, &device) >= 0 && count) properties2(device, &properties);
    ((PFN_vkDestroyInstance)p_vkGetInstanceProcAddr(instance, "vkDestroyInstance"))(instance, NULL);
    return properties.properties.vendorID != 0;
}

VkResult win32u_create_device(struct instance *instance, struct device *device)
{
    float priority = 1;
    VkDeviceQueueCreateInfo queue = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
                                      .pQueuePriorities = &priority };
    VkDeviceCreateInfo info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1,
                                .pQueueCreateInfos = &queue };
    VkPhysicalDevice physical;
    uint32_t count = 1;
    VkResult res = instance->vkEnumeratePhysicalDevices(instance->host, &count, &physical);

    if (res < 0 || !count) return res < 0 ? res : VK_ERROR_INITIALIZATION_FAILED;
    if ((res = instance->vkCreateDevice(physical, &info, NULL, &device->host))) return res;
#define F(name) device->name = (PFN_##name)p_vkGetDeviceProcAddr(device->host, #name);
    DEVICE_FUNCTIONS
#undef F
    return VK_SUCCESS;
}
