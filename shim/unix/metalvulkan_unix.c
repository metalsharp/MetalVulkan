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
 * and turns on MoltenVK's ray tracing pipelines, which Direct3D 12's feature level 12_2 needs. MetalVulkan's DXGI,
 * Direct3D 11 and 9 load metalvulkan.dll before they open Vulkan, so this mostly runs first. Not always: Wine opens
 * Vulkan by itself when a process has to list the displays and their GPUs, which a program that makes windows before
 * it loads a Direct3D DLL can come to first. Then win32u is given MetalVulkan's MoltenVK in place of the Wine's own
 * (see "When Wine has opened its MoltenVK already"). Where that can't be, it changes nothing and says so.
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
#include <mach-o/getsect.h>
#include <mach-o/loader.h>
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

/* The Vulkan drivers and loaders this process has loaded, other than ours: the next one from *image on, if any. */
static const char *loaded_vulkan(const char *ours, uint32_t *image)
{
    for (uint32_t count = _dyld_image_count(); *image < count;)
    {
        const char *path = _dyld_get_image_name((*image)++), *base;
        if (!path) continue;
        base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
        if (strncmp(base, "libMoltenVK", 11) && strncmp(base, "libvulkan", 9)) continue;
        if (!strcmp(path, ours)) continue;
        return path;
    }
    return NULL;
}

/* When Wine has opened its MoltenVK already
 *
 * Wine 11 and 12 (and CrossOver 26) open Vulkan once in a process, in win32u.so, and keep a few of the driver's
 * functions in static variables there and in winevulkan.so. Every instance starts from those: vkCreateInstance makes
 * it, vkGetInstanceProcAddr and vkGetDeviceProcAddr find its functions, which are kept with it. So a process moves to
 * MetalVulkan's MoltenVK when those variables get its functions instead. An instance made before (win32u's own, which
 * lists the GPUs) keeps the driver that made it, and that driver stays loaded. */
typedef void (*function_t)(void);
typedef function_t (*get_proc_addr_t)(void *handle, const char *name);

enum { INSTANCE_PROC, DEVICE_PROC };
static struct
{
    const char *name;
    function_t wine, ours;
} functions[] =
{
    { "vkGetInstanceProcAddr" }, { "vkGetDeviceProcAddr" },
    { "vkCreateInstance" }, { "vkEnumerateInstanceVersion" },
    { "vkEnumerateInstanceExtensionProperties" }, { "vkEnumerateInstanceLayerProperties" },
};
#define FUNCTION_COUNT (sizeof(functions) / sizeof(functions[0]))

/* Whether an instance or a device is of MetalVulkan's MoltenVK. A handle points to the Vulkan loader's word, then to
 * MoltenVK's object, whose table of virtual functions lies in the library that made it. */
static int is_ours(void *handle)
{
    void **object = ((void **)handle)[1];
    Dl_info made_by, ours;
    return object && dladdr(*object, &made_by) && dladdr((void *)functions[INSTANCE_PROC].ours, &ours) &&
           made_by.dli_fbase == ours.dli_fbase;
}

/* MoltenVK's, with what win32u needs of a Vulkan 1.0 instance (wine_vulkan.c) */
extern function_t vkGetInstanceProcAddr(void *instance, const char *name);

static function_t get_instance_proc_addr(void *instance, const char *name)
{
    if (!instance || is_ours(instance)) return vkGetInstanceProcAddr(instance, name);
    return ((get_proc_addr_t)functions[INSTANCE_PROC].wine)(instance, name);
}

static function_t get_device_proc_addr(void *device, const char *name)
{
    function_t get = !device || is_ours(device) ? functions[DEVICE_PROC].ours : functions[DEVICE_PROC].wine;
    return ((get_proc_addr_t)get)(device, name);
}

/* Calls visit for each word of the variables of the unix libraries in which a Wine keeps its Vulkan driver. */
static void each_variable(void (*visit)(function_t *word, void *arg), void *arg)
{
    for (uint32_t i = 0, count = _dyld_image_count(); i < count; i++)
    {
        const char *path = _dyld_get_image_name(i), *base = path ? strrchr(path, '/') : NULL;
        const struct mach_header_64 *header = (const struct mach_header_64 *)_dyld_get_image_header(i);
        const struct load_command *command;

        if (!base || !header) continue;
        if (strcmp(base, "/win32u.so") && strcmp(base, "/winevulkan.so") && strcmp(base, "/winemac.so")) continue;
        command = (const struct load_command *)(header + 1);
        for (uint32_t c = 0; c < header->ncmds; c++)
        {
            const struct segment_command_64 *segment = (const struct segment_command_64 *)command;
            command = (const struct load_command *)((const char *)command + command->cmdsize);
            if (segment->cmd != LC_SEGMENT_64 || strcmp(segment->segname, "__DATA")) continue;
            function_t *word = (function_t *)(segment->vmaddr + _dyld_get_image_vmaddr_slide(i));
            function_t *end = word + segment->vmsize / sizeof(*word);
            for (; word < end; word++) visit(word, arg);
        }
    }
}

struct library_code
{
    uintptr_t start, end;
    int held;            /* how many of its functions Wine holds */
    const char *other;   /* one that isn't in functions[] */
};

static void count_held(function_t *word, void *arg)
{
    struct library_code *code = arg;
    uintptr_t value = (uintptr_t)*word;
    Dl_info info;

    if (value < code->start || value >= code->end) return;
    code->held++;
    for (size_t i = 0; i < FUNCTION_COUNT; i++) if (*word == functions[i].wine) return;
    code->other = dladdr((void *)value, &info) && info.dli_sname ? info.dli_sname : "an unnamed function";
}

static void replace_held(function_t *word, void *arg)
{
    for (size_t i = 0; i < FUNCTION_COUNT; i++)
        if (*word && *word == functions[i].wine)
        {
            __atomic_store_n(word, i == INSTANCE_PROC ? (function_t)get_instance_proc_addr :
                                   i == DEVICE_PROC ? (function_t)get_device_proc_addr : functions[i].ours,
                             __ATOMIC_RELEASE);
            return;
        }
}

enum wine_driver
{
    NOT_OPENED,    /* the library is loaded, but not by Wine's Vulkan, which will open what the variables name */
    REPLACEABLE,   /* Wine's Vulkan runs on it, and can be given MetalVulkan's (use_ours) */
    FIXED,         /* Wine's Vulkan runs on it, and stays there */
};

/* What Wine does with a Vulkan library this process has loaded. why gets the reason for FIXED. */
static enum wine_driver wine_driver(const char *path, const char *ours, char *why, size_t why_size)
{
    void *library = dlopen(path, RTLD_NOW | RTLD_NOLOAD), *replacement;
    struct library_code code = { 0 };
    unsigned long size = 0;
    Dl_info info;

    for (size_t i = 0; i < FUNCTION_COUNT; i++)
        functions[i].wine = library ? (function_t)dlsym(library, functions[i].name) : NULL;
    if (!functions[INSTANCE_PROC].wine) return NOT_OPENED;   /* win32u needs it of a driver */
    if (dladdr((void *)functions[INSTANCE_PROC].wine, &info))
        code.start = (uintptr_t)getsegmentdata(info.dli_fbase, "__TEXT", &size);
    code.end = code.start + size;
    each_variable(count_held, &code);
    if (!code.held) return NOT_OPENED;

    /* A Vulkan loader finds its drivers itself, and has instance extensions of its own that Wine now counts on */
    if (strncmp(strrchr(path, '/') ? strrchr(path, '/') + 1 : path, "libMoltenVK", 11))
        snprintf(why, why_size, "it is a Vulkan loader");
    /* Older Wines keep functions that work on the instances and devices themselves, which can't be of two drivers */
    else if (code.other)
        snprintf(why, why_size, "Wine holds its %s", code.other);
    else if (!(replacement = dlopen(ours, RTLD_NOW | RTLD_LOCAL)))
        snprintf(why, why_size, "%s", dlerror());
    else
    {
        for (size_t i = 0; i < FUNCTION_COUNT; i++)
            if (!(functions[i].ours = (function_t)dlsym(replacement, functions[i].name)))
            {
                snprintf(why, why_size, "%s has no %s", ours, functions[i].name);
                return FIXED;
            }
        return REPLACEABLE;
    }
    return FIXED;
}

static void use_ours(void)
{
    each_variable(replace_held, NULL);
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

    char why[256] = "";
    uint32_t image = 0;
    enum wine_driver state = NOT_OPENED;
    while ((other = loaded_vulkan(moltenvk, &image)))
        if ((state = wine_driver(other, moltenvk, why, sizeof(why))) != NOT_OPENED) break;
    if (state == FIXED)
    {
        params->status = METALVULKAN_TOO_LATE;
        message(params, "this process already opened %s, so it keeps that Vulkan driver (%s): MetalVulkan's Direct3D "
                "can't start here unless that driver can run it", other, why);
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
    if (state == REPLACEABLE) use_ours();
    message(params, "Vulkan runs on %s%s%s", moltenvk, other ? ", in place of " : "", other ? other : "");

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
