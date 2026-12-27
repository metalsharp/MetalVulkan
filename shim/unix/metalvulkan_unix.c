/* metalvulkan.so: MetalVulkan's Wine module, unix side.
 *
 * MetalVulkan needs Wine's Vulkan to run on its own MoltenVK, with the settings Direct3D 12 needs. MetalSharp Wine
 * does that itself; other Wines (CrossOver, Gcenx's and other WineHQ builds, Sikarugir, Whisky) open their own
 * MoltenVK. This library changes that from inside the process, before Wine first opens a Vulkan driver, through the
 * variables Wine's Vulkan reads when it does:
 *
 *   VK_DRIVER_FILES   Wines that open the Khronos Vulkan loader (Gcenx's builds), which reads the MoltenVK manifest
 *   CX_LIBVULKAN      CrossOver and Wines from its sources (WineCX), whose win32u opens the library it names instead
 *                     of its own libMoltenVK.dylib, when CX_ACTIVE_GRAPHICS_BACKEND says wined3d (set so here). It
 *                     names metalvulkan.so itself, which hands out MoltenVK's functions (wine_vulkan.c)
 *
 * and turns on MoltenVK's ray tracing pipelines, which Direct3D 12's feature level 12_2 needs. Wine opens Vulkan
 * lazily, at a process's first Vulkan or DXGI call, and MetalVulkan's DXGI, Direct3D 11 and 9 load metalvulkan.dll
 * before theirs, so this runs first. If another driver is already loaded, it changes nothing and says so.
 *
 * The files beside this library:
 *
 *   metalvulkan.so
 *   metalvulkan/libMoltenVK.dylib, libmetalirconverter.dylib, libdxbcconverter.dylib, MoltenVK_icd.json
 *
 * Variables (in the prefix's Windows environment, e.g. HKCU\Environment, or the process's own):
 *
 *   METALVULKAN=0                   leave Wine's Vulkan alone
 *   METALVULKAN_DEBUG=1             say what was done, on stderr
 *   MVK_CONFIG_*, METALSHARP_*, VK_LOADER_DEBUG
 *                                   passed to MoltenVK (and the Vulkan loader), which read them from the unix side
 */
#include <dlfcn.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../metalvulkan.h"

typedef int NTSTATUS;
typedef NTSTATUS (*unixlib_entry_t)(void *args);

static void message(struct metalvulkan_init_params *params, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(params->message, sizeof(params->message), fmt, args);
    va_end(args);
}

static int debug(void)
{
    const char *value = getenv("METALVULKAN_DEBUG");
    return value && *value && strcmp(value, "0");
}

/* The Windows variables that configure the unix side: MoltenVK reads its settings with getenv. */
static int passed_through(const char *name)
{
    static const char *const prefixes[] = { "MVK_CONFIG_", "MVK_DEBUG", "METALSHARP_", "METALVULKAN", "VK_LOADER_" };
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
        if (!strncmp(name, prefixes[i], strlen(prefixes[i]))) return 1;
    return 0;
}

static void apply_environment(const struct metalvulkan_init_params *params)
{
    const char *entry = (const char *)(uintptr_t)params->env;
    const char *end = entry + params->env_size;
    char name[256];

    if (!entry) return;
    while (entry < end && *entry)
    {
        size_t len = strnlen(entry, end - entry);
        const char *equals = memchr(entry, '=', len);
        if (equals && equals > entry && (size_t)(equals - entry) < sizeof(name))
        {
            memcpy(name, entry, equals - entry);
            name[equals - entry] = 0;
            if (passed_through(name)) setenv(name, equals + 1, 1);
        }
        entry += len + 1;
    }
}

/* The Vulkan driver or loader this process has already opened, other than ours, if any. */
static const char *loaded_vulkan(const char *ours)
{
    for (uint32_t i = 0, count = _dyld_image_count(); i < count; i++)
    {
        const char *path = _dyld_get_image_name(i), *base;
        if (!path) continue;
        base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
        if (strncmp(base, "libMoltenVK", 11) && strncmp(base, "libvulkan", 9)) continue;
        if (!strcmp(path, ours)) continue;
        return path;
    }
    return NULL;
}

/* MetalSharp Wine runs MetalVulkan itself, with its own MoltenVK and settings. */
static int metalsharp_wine(void)
{
    for (uint32_t i = 0, count = _dyld_image_count(); i < count; i++)
    {
        const char *path = _dyld_get_image_name(i);
        if (path && strstr(path, "/ntdll.so") && strstr(path, "MetalSharp")) return 1;
    }
    return 0;
}

static NTSTATUS init(void *args)
{
    struct metalvulkan_init_params *params = args;
    char module[PATH_MAX], dir[PATH_MAX], moltenvk[PATH_MAX], manifest[PATH_MAX];
    const char *value, *other;
    Dl_info info;

    apply_environment(params);

    if ((value = getenv("METALVULKAN")) && !strcmp(value, "0"))
    {
        params->status = METALVULKAN_DISABLED;
        message(params, "METALVULKAN=0: Wine's own Vulkan driver is used");
        goto done;
    }
    if (metalsharp_wine() && !((value = getenv("METALVULKAN")) && !strcmp(value, "force")))
    {
        params->status = METALVULKAN_NATIVE_WINE;
        message(params, "MetalSharp Wine runs MetalVulkan itself; nothing changed");
        goto done;
    }

    if (!dladdr((void *)init, &info) || !info.dli_fname || !realpath(info.dli_fname, module))
    {
        params->status = METALVULKAN_NO_MOLTENVK;
        message(params, "can't find metalvulkan.so's own path");
        goto done;
    }
    strcpy(dir, module);
    *strrchr(dir, '/') = 0;
    snprintf(moltenvk, sizeof(moltenvk), "%s/metalvulkan/libMoltenVK.dylib", dir);
    snprintf(manifest, sizeof(manifest), "%s/metalvulkan/MoltenVK_icd.json", dir);
    if (access(moltenvk, R_OK) || access(manifest, R_OK))
    {
        params->status = METALVULKAN_NO_MOLTENVK;
        message(params, "no MoltenVK at %s", moltenvk);
        goto done;
    }
    if ((other = loaded_vulkan(moltenvk)))
    {
        params->status = METALVULKAN_TOO_LATE;
        message(params, "this process already opened %s, so it keeps that Vulkan driver", other);
        goto done;
    }

    /* The Khronos loader (Gcenx's Wines) reads the manifests these name, instead of the Wine's own, at its first
     * instance; CrossOver's win32u opens CX_LIBVULKAN instead of its libMoltenVK.dylib: this library, for the
     * function that win32u wrongly asks of a Vulkan 1.0 instance (wine_vulkan.c). */
    setenv("VK_DRIVER_FILES", manifest, 1);
    setenv("VK_ICD_FILENAMES", manifest, 1);
    unsetenv("VK_ADD_DRIVER_FILES");
    setenv("CX_LIBVULKAN", module, 1);
    /* CrossOver's win32u takes CX_LIBVULKAN only when the backend its compatibility database chose at the process's
     * start is wined3d, Wine's own Direct3D; for D3DMetal, DXMT or DXVK it opens its own MoltenVK. This process
     * runs MetalVulkan's Direct3D instead of any of them, so it is told so. WineCX has no such database: there the
     * variable is unset unless a launcher sets it, and win32u then opens its own MoltenVK too. (win32u reads this
     * again only to answer D3DMetal's own adapter query, which MetalVulkan doesn't make, and where unset and wined3d
     * are the same. Other Wines don't read it.) */
    value = getenv("CX_ACTIVE_GRAPHICS_BACKEND");
    if (!value || strcmp(value, "wined3d"))
    {
        if (value) setenv("METALVULKAN_CX_GRAPHICS_BACKEND", value, 1);
        setenv("CX_ACTIVE_GRAPHICS_BACKEND", "wined3d", 1);
    }
    /* Ray tracing pipelines: D3D12 feature level 12_2 and DXR 1.1 */
    setenv("MVK_CONFIG_ENABLE_EXPERIMENTAL_RAY_TRACING", "1", 0);

    params->status = METALVULKAN_CONFIGURED;
    message(params, "Vulkan runs on %s", moltenvk);

done:
    if (debug() || params->status == METALVULKAN_TOO_LATE)
        fprintf(stderr, "metalvulkan: %s\n", params->message);
    return 0;
}

static NTSTATUS query(void *args)
{
    struct metalvulkan_query_params *params = args;
    size_t used = 0;

    params->loaded[0] = 0;
    for (uint32_t i = 0, count = _dyld_image_count(); i < count; i++)
    {
        const char *path = _dyld_get_image_name(i), *base;
        if (!path) continue;
        base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
        if (strncmp(base, "libMoltenVK", 11) && strncmp(base, "libvulkan", 9)) continue;
        used += snprintf(params->loaded + used, used < sizeof(params->loaded) ? sizeof(params->loaded) - used : 0,
                         "%s%s", used ? ";" : "", path);
        if (used >= sizeof(params->loaded)) break;
    }
    return 0;
}

__attribute__((visibility("default"))) const unixlib_entry_t __wine_unix_call_funcs[] = { init, query };
/* WoW64: 32-bit programs pass the same structures, whose pointers are 64 bits wide */
__attribute__((visibility("default"))) const unixlib_entry_t __wine_unix_call_wow64_funcs[] = { init, query };
