/* openorder.c: which MoltenVK a Wine runs on, by when metalvulkan.so is loaded. Run by tests/openorder/run.sh.
 *
 *   openorder CASE METALVULKAN WINE_DRIVER OUR_DRIVER
 *
 *   first       the module, then Wine's Vulkan, which opens what CX_LIBVULKAN names
 *   late        Wine's Vulkan, an instance and a device of a program, then the module (issue #79)
 *   loaded      as first, with the Wine's MoltenVK loaded by something other than Wine's Vulkan
 *   older-wine  as late, with a Wine that also keeps functions the module can't replace: it says so, changes nothing
 *   loader      as late, with WINE_DRIVER named as a Vulkan loader: the same
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../shim/metalvulkan.h"
#include "win32u.h"

static int failures;

static void check(int ok, const char *what)
{
    if (ok) return;
    printf("FAIL %s\n", what);
    failures++;
}

/* The library a function is in, by its path */
static int is_in(void *function, const char *path)
{
    Dl_info info;
    char real[4096];
    return function && dladdr(function, &info) && realpath(info.dli_fname, real) && !strcmp(real, path);
}

static int instance_in(const struct instance *i, const char *path)
{
#define F(name) && is_in((void *)i->name, path)
    return 1 INSTANCE_FUNCTIONS;
#undef F
}

static int device_in(const struct device *d, const char *path)
{
#define F(name) && is_in((void *)d->name, path)
    return 1 DEVICE_FUNCTIONS;
#undef F
}

static int device_works(const struct device *d)
{
    VkFenceCreateInfo info = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence;
    VkQueue queue;
    d->vkGetDeviceQueue(d->host, 0, 0, &queue);
    if (d->vkCreateFence(d->host, &info, NULL, &fence) || d->vkQueueSubmit(queue, 0, NULL, fence)) return 0;
    if (d->vkWaitForFences(d->host, 1, &fence, VK_TRUE, 5000000000ull)) return 0;
    d->vkDestroyFence(d->host, fence, NULL);
    return 1;
}

/* Makes an instance (unless there is one) and a device through win32u, and checks that they are of a library and work */
static void use(struct instance *instance, const char *path, const char *what)
{
    struct instance made = { 0 };
    struct device device = { 0 };

    if (!instance)
    {
        instance = &made;
        if (win32u_create_instance(instance)) { check(0, what); return; }
    }
    if (win32u_create_device(instance, &device)) { check(0, what); return; }
    check(instance_in(instance, path) && device_in(&device, path) && device_works(&device), what);
    device.vkDestroyDevice(device.host, NULL);
    if (instance == &made) made.vkDestroyInstance(made.host, NULL);
}

int main(int argc, char **argv)
{
    struct metalvulkan_init_params params = { 0 };
    int (**calls)(void *);
    const char *name, *wine, *ours, *driver;
    struct instance before = { 0 };
    int late, stays;
    void *module;

    if (argc != 5) return 2;
    name = argv[1]; wine = argv[3]; ours = argv[4];
    stays = !strcmp(name, "older-wine") || !strcmp(name, "loader");
    late = stays || !strcmp(name, "late");

    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strcmp(name, "loaded")) check(!!dlopen(wine, RTLD_NOW), "loading the Wine's MoltenVK");
    if (late)
    {
        if (!win32u_open(wine, !strcmp(name, "older-wine")) || win32u_create_instance(&before)) return 2;
        use(NULL, wine, "the Wine's driver, before the module");
    }

    if (!(module = dlopen(argv[2], RTLD_NOW)) || !(calls = dlsym(module, "__wine_unix_call_funcs")))
    {
        printf("FAIL %s\n", dlerror());
        return 1;
    }
    calls[metalvulkan_init](&params);
    check(params.status == (stays ? METALVULKAN_TOO_LATE : METALVULKAN_CONFIGURED), "the module's status");

    if (!late)
    {
        if (!(driver = getenv("CX_LIBVULKAN")) || !win32u_open(driver, 0)) return 2;
        use(NULL, ours, "MetalVulkan's MoltenVK, opened by Wine");
        check(win32u_finds_properties2(), "vkGetPhysicalDeviceProperties2 of a Vulkan 1.0 instance");
    }
    else
    {
        use(NULL, stays ? wine : ours, "a new instance and device");
        use(&before, wine, "a new device of the instance made before");
        use(NULL, stays ? wine : ours, "a second new instance and device");
        if (!stays) check(win32u_finds_properties2(), "vkGetPhysicalDeviceProperties2 of a Vulkan 1.0 instance");
        before.vkDestroyInstance(before.host, NULL);
    }
    printf("%s %s: status %u, %s\n", failures ? "FAIL" : "ok", name, params.status, params.message);
    return failures;
}
