/* metalvulkan.so as the Vulkan library that CrossOver's win32u opens (CX_LIBVULKAN, see metalvulkan_unix.c). A win32u
 * that opened its own MoltenVK first gets the same vkGetInstanceProcAddr with MetalVulkan's.
 *
 * win32u takes two functions from that library, vkGetInstanceProcAddr and vkGetDeviceProcAddr. These are MoltenVK's,
 * with one difference, for a mistake in the win32u of Wine 11.0 and later, CrossOver 26.3's included:
 *
 * In a 32-bit program, when the program makes an instance or win32u makes its own to look for GPUs, and the driver has
 * VK_EXT_map_memory_placed, win32u asks for the extension's alignment with vkGetPhysicalDeviceProperties2. That is a
 * function of Vulkan 1.1, and win32u's own instance is a Vulkan 1.0 one with VK_KHR_get_physical_device_properties2.
 * MoltenVK answers NULL there, as the specification says, and win32u calls it. The call was under a pthread_once and
 * may be under the lock of the display devices, so the process hangs at one of its next calls of either.
 *
 * Here such an instance gets vkGetPhysicalDeviceProperties2KHR for that name, which is the same function. MoltenVK
 * itself is unchanged, so only the processes that metalvulkan.so was loaded in, and their children, see the
 * difference. Wines that open the Khronos Vulkan loader don't come through here.
 */
#include <dlfcn.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))

typedef void (*vk_function)(void);
typedef vk_function (*get_proc_addr)(void *object, const char *name);

static get_proc_addr instance_proc_addr, device_proc_addr;

static void load(void)
{
    char path[PATH_MAX], moltenvk[PATH_MAX];
    void *driver = NULL;
    Dl_info info;

    /* Found from this library's own path: a child process has CX_LIBVULKAN from its parent, without init() */
    if (dladdr((void *)load, &info) && info.dli_fname && realpath(info.dli_fname, path))
    {
        *strrchr(path, '/') = 0;
        snprintf(moltenvk, sizeof(moltenvk), "%s/metalvulkan/libMoltenVK.dylib", path);
        driver = dlopen(moltenvk, RTLD_NOW);
    }
    if (driver)
    {
        instance_proc_addr = (get_proc_addr)dlsym(driver, "vkGetInstanceProcAddr");
        device_proc_addr = (get_proc_addr)dlsym(driver, "vkGetDeviceProcAddr");
    }
    if (!instance_proc_addr || !device_proc_addr)
    {
        const char *error = dlerror();
        fprintf(stderr, "metalvulkan: can't open MoltenVK: %s\n", error ? error : "its functions are missing");
        instance_proc_addr = device_proc_addr = NULL;
    }
}

static void load_once(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, load);
}

/* Without a MoltenVK: win32u calls the first two functions it asks for without looking whether it got them. */
static int no_extensions(const char *layer, unsigned int *count, void *properties)
{
    (void)layer; (void)count; (void)properties;
    return -9; /* VK_ERROR_INCOMPATIBLE_DRIVER */
}

static int no_instance(const void *info, const void *allocator, void *instance)
{
    (void)info; (void)allocator; (void)instance;
    return -9;
}

EXPORT vk_function vkGetInstanceProcAddr(void *instance, const char *name)
{
    vk_function function;

    load_once();
    if (!instance_proc_addr)
    {
        if (!strcmp(name, "vkEnumerateInstanceExtensionProperties")) return (vk_function)no_extensions;
        if (!strcmp(name, "vkCreateInstance")) return (vk_function)no_instance;
        return NULL;
    }
    function = instance_proc_addr(instance, name);
    /* NULL too for an instance without the extension */
    if (!function && instance && !strcmp(name, "vkGetPhysicalDeviceProperties2"))
        function = instance_proc_addr(instance, "vkGetPhysicalDeviceProperties2KHR");
    return function;
}

EXPORT vk_function vkGetDeviceProcAddr(void *device, const char *name)
{
    load_once();
    return device_proc_addr ? device_proc_addr(device, name) : NULL;
}
