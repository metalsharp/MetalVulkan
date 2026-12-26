/* metalvulkan.so (shim/unix) without a Wine: calls it as metalvulkan.dll does, and then opens Vulkan as the win32u of
 * CrossOver and WineCX does (dlls/win32u/vulkan.c), with an instance such as win32u makes to look for GPUs.
 *
 *   winevulkan metalvulkan.so          CX_ACTIVE_GRAPHICS_BACKEND as the caller has it, or unset
 *   winevulkan metalvulkan.so broken   MoltenVK can't be opened: Vulkan is refused, and nothing crashes
 * Exits with the number of failed checks. */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "../../shim/metalvulkan.h"

typedef int (*unix_call)(void *args);

static int failed;

static void check(const char *what, int ok)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    failed += !ok;
}

static PFN_vkGetInstanceProcAddr get;

/* An instance with no VkApplicationInfo is a Vulkan 1.0 one */
static VkInstance instance_of(uint32_t version, const char *extension)
{
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)get(NULL, "vkCreateInstance");
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = version };
    VkInstanceCreateInfo info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = version ? &app : NULL,
                                  .enabledExtensionCount = extension ? 1 : 0, .ppEnabledExtensionNames = &extension };
    VkInstance instance = VK_NULL_HANDLE;
    VkResult result = create(&info, NULL, &instance);
    if (result) printf("     vkCreateInstance: %d\n", result);
    return instance;
}

static uint32_t alignment(PFN_vkGetPhysicalDeviceProperties2 properties2, VkPhysicalDevice device)
{
    VkPhysicalDeviceMapMemoryPlacedPropertiesEXT placed = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAP_MEMORY_PLACED_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 properties = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &placed };
    properties2(device, &properties);
    return (uint32_t)placed.minPlacedMemoryMapAlignment;
}

int main(int argc, char **argv)
{
    static const char gpdp2[] = "VK_KHR_get_physical_device_properties2";
    struct metalvulkan_init_params params = { 0 };
    const char *backend = getenv("CX_ACTIVE_GRAPHICS_BACKEND"), *library, *kept;
    char *before = backend ? strdup(backend) : NULL;
    int broken = argc > 2 && !strcmp(argv[2], "broken");
    PFN_vkEnumerateInstanceExtensionProperties extensions;
    PFN_vkEnumeratePhysicalDevices devices;
    VkPhysicalDevice device;
    VkInstance instance;
    uint32_t count = 0;
    void *module, *vulkan;
    unix_call *calls;

    if (argc < 2 || !(module = dlopen(argv[1], RTLD_NOW)) || !(calls = dlsym(module, "__wine_unix_call_funcs")))
    {
        fprintf(stderr, "can't open metalvulkan.so: %s\n", dlerror());
        return 2;
    }
    calls[metalvulkan_init](&params);
    printf("     %s\n", params.message);
    check("the module configured Vulkan", params.status == METALVULKAN_CONFIGURED);

    /* win32u: CX_LIBVULKAN counts only with this backend */
    backend = getenv("CX_ACTIVE_GRAPHICS_BACKEND");
    check("the graphics backend is wined3d", backend && !strcmp(backend, "wined3d"));
    kept = getenv("METALVULKAN_CX_GRAPHICS_BACKEND");
    if (before && strcmp(before, "wined3d")) check("the backend there was is kept", kept && !strcmp(kept, before));
    else check("no other backend is named", !kept);
    if (!(library = getenv("CX_LIBVULKAN")) || !(vulkan = dlopen(library, RTLD_NOW)))
    {
        fprintf(stderr, "can't open CX_LIBVULKAN: %s\n", dlerror());
        return failed + 1;
    }
    get = (PFN_vkGetInstanceProcAddr)dlsym(vulkan, "vkGetInstanceProcAddr");
    check("it has vkGetInstanceProcAddr and vkGetDeviceProcAddr", get && dlsym(vulkan, "vkGetDeviceProcAddr"));
    if (!get) return failed;

    extensions = (PFN_vkEnumerateInstanceExtensionProperties)get(NULL, "vkEnumerateInstanceExtensionProperties");
    if (broken)
    {
        check("no extensions without a MoltenVK", extensions && extensions(NULL, &count, NULL) < 0);
        check("no instance without a MoltenVK", !instance_of(0, NULL));
        return failed;
    }
    check("instance extensions", extensions && !extensions(NULL, &count, NULL) && count);

    /* win32u's own instance */
    if (!(instance = instance_of(0, gpdp2))) return failed + 1;
    devices = (PFN_vkEnumeratePhysicalDevices)get(instance, "vkEnumeratePhysicalDevices");
    count = 1;
    if (devices(instance, &count, &device) < 0 || !count)
    {
        printf("FAIL no GPU\n");
        return failed + 1;
    }
    PFN_vkGetPhysicalDeviceProperties2 core = (PFN_vkGetPhysicalDeviceProperties2)get(instance, "vkGetPhysicalDeviceProperties2");
    PFN_vkGetPhysicalDeviceProperties2 khr = (PFN_vkGetPhysicalDeviceProperties2)get(instance, "vkGetPhysicalDeviceProperties2KHR");
    check("1.0 with the extension: vkGetPhysicalDeviceProperties2 is there", core && core == khr);
    if (core)
    {
        uint32_t align = alignment(core, device);
        printf("     placed maps are aligned to %u\n", align);
        check("and it tells how placed maps are aligned", align && !(align & (align - 1)));
    }
    /* Nothing else is there that shouldn't be */
    check("1.0: no vkGetPhysicalDeviceFeatures2", !get(instance, "vkGetPhysicalDeviceFeatures2"));
    check("1.0: no vkGetPhysicalDeviceMemoryProperties2", !get(instance, "vkGetPhysicalDeviceMemoryProperties2"));

    if (!(instance = instance_of(0, NULL))) return failed + 1;
    check("1.0 without the extension: no vkGetPhysicalDeviceProperties2", !get(instance, "vkGetPhysicalDeviceProperties2"));
    if (!(instance = instance_of(VK_API_VERSION_1_3, NULL))) return failed + 1;
    check("1.3: vkGetPhysicalDeviceProperties2 is there", !!get(instance, "vkGetPhysicalDeviceProperties2"));
    return failed;
}
