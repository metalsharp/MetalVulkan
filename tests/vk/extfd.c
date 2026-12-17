// VK_KHR_external_memory_fd and VK_KHR_external_semaphore_fd: what one device writes to a buffer or an image,
// another device that imported the memory reads, with exported binary semaphores for the order. Images change
// hands with queue family ownership transfers; those Metal has no linear textures for are copied then.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>
static int failures;
#define CHECK(x) do { VkResult r_ = (x); if (r_) { printf("line %d: %d\nFAIL\n", __LINE__, r_); exit(1); } } while (0)
#define FD_MEM VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT
#define FD_SEM VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT

typedef struct {
    VkPhysicalDevice phys; VkDevice dev; VkQueue queue; VkCommandBuffer cmd;
    PFN_vkGetMemoryFdKHR getMemoryFd; PFN_vkGetSemaphoreFdKHR getSemaphoreFd; PFN_vkImportSemaphoreFdKHR importSemaphoreFd;
} Dev;
static Dev makeDev(VkPhysicalDevice phys) {
    Dev d = {phys};
    float one = 1;
    VkDeviceQueueCreateInfo qc = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &one};
    const char* ext[] = {"VK_KHR_external_memory_fd", "VK_KHR_external_semaphore_fd"};
    VkDeviceCreateInfo dc = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .enabledExtensionCount = 2, .ppEnabledExtensionNames = ext};
    CHECK(vkCreateDevice(phys, &dc, NULL, &d.dev));
    vkGetDeviceQueue(d.dev, 0, 0, &d.queue);
    VkCommandPoolCreateInfo pc = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(d.dev, &pc, NULL, &pool));
    VkCommandBufferAllocateInfo ca = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(d.dev, &ca, &d.cmd));
    d.getMemoryFd = (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(d.dev, "vkGetMemoryFdKHR");
    d.getSemaphoreFd = (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(d.dev, "vkGetSemaphoreFdKHR");
    d.importSemaphoreFd = (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(d.dev, "vkImportSemaphoreFdKHR");
    return d;
}
// Exportable memory for *fd < 0, whose descriptor comes back in it; else imports *fd.
static VkDeviceMemory allocate(Dev* d, VkMemoryRequirements r, VkMemoryPropertyFlags want, int* fd) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(d->phys, &mp);
    uint32_t t = 0;
    while (!(r.memoryTypeBits >> t & 1) || (mp.memoryTypes[t].propertyFlags & want) != want) { t++; }
    VkExportMemoryAllocateInfo ex = {VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, NULL, FD_MEM};
    VkImportMemoryFdInfoKHR im = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR, NULL, FD_MEM, fd ? *fd : -1};
    VkMemoryAllocateInfo a = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, !fd ? NULL : *fd < 0 ? (void*)&ex : (void*)&im, r.size, t};
    VkDeviceMemory m;
    CHECK(vkAllocateMemory(d->dev, &a, NULL, &m));
    if (fd && *fd < 0) {
        VkMemoryGetFdInfoKHR g = {VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, m, FD_MEM};
        CHECK(d->getMemoryFd(d->dev, &g, fd));
    }
    return m;
}
typedef struct { VkBuffer b; unsigned char* p; } Buf;
static Buf makeBuf(Dev* d, VkDeviceSize size, int* fd) {
    VkExternalMemoryBufferCreateInfo x = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO, NULL, FD_MEM};
    VkBufferCreateInfo c = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, fd ? &x : NULL, .size = size, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    Buf b;
    CHECK(vkCreateBuffer(d->dev, &c, NULL, &b.b));
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(d->dev, b.b, &r);
    VkDeviceMemory m = allocate(d, r, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, fd);
    CHECK(vkBindBufferMemory(d->dev, b.b, m, 0));
    CHECK(vkMapMemory(d->dev, m, 0, VK_WHOLE_SIZE, 0, (void**)&b.p));
    return b;
}
static VkSemaphore makeSem(Dev* d, int* fd) {
    VkExportSemaphoreCreateInfo x = {VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO, NULL, FD_SEM};
    VkSemaphoreCreateInfo c = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, *fd < 0 ? &x : NULL};
    VkSemaphore s;
    CHECK(vkCreateSemaphore(d->dev, &c, NULL, &s));
    if (*fd < 0) {
        VkSemaphoreGetFdInfoKHR g = {VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR, NULL, s, FD_SEM};
        CHECK(d->getSemaphoreFd(d->dev, &g, fd));
    } else {
        VkImportSemaphoreFdInfoKHR i = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR, NULL, s, 0, FD_SEM, *fd};
        CHECK(d->importSemaphoreFd(d->dev, &i));
    }
    return s;
}
static void begin(Dev* d) {
    VkCommandBufferBeginInfo b = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK(vkBeginCommandBuffer(d->cmd, &b));
}
static void submit(Dev* d, VkSemaphore wait, VkSemaphore signal) {
    VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    CHECK(vkEndCommandBuffer(d->cmd));
    VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, wait ? 1 : 0, &wait, &all, 1, &d->cmd, signal ? 1 : 0, &signal};
    CHECK(vkQueueSubmit(d->queue, 1, &s, VK_NULL_HANDLE));
}
static void barrier(Dev* d, VkImage i, VkImageLayout from, VkImageLayout to, uint32_t src, uint32_t dst) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                              from, to, src, dst, i, {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS}};
    vkCmdPipelineBarrier(d->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}
typedef struct { const char* name; VkImageType type; VkExtent3D size; uint32_t layers, levels; VkImageTiling tiling; } Shape;
static VkImage makeImage(Dev* d, const Shape* s, int* fd) {
    VkExternalMemoryImageCreateInfo x = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, NULL, FD_MEM};
    VkImageCreateInfo c = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &x, .imageType = s->type, .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = s->size, .mipLevels = s->levels,
                           .arrayLayers = s->layers, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = s->tiling, .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    VkImage i;
    CHECK(vkCreateImage(d->dev, &c, NULL, &i));
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(d->dev, i, &r);
    CHECK(vkBindImageMemory(d->dev, i, allocate(d, r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, fd), 0));
    return i;
}
static uint32_t at(uint32_t x, uint32_t l) { return x >> l ? x >> l : 1; }
static void result(const char* name, int ok) { printf("%-24s %s\n", name, ok ? "ok" : "WRONG"); failures += !ok; }

int main(void) {
    VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_2};
    VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai};
    VkInstance inst;
    CHECK(vkCreateInstance(&ic, NULL, &inst));
    uint32_t n = 1;
    VkPhysicalDevice phys;
    vkEnumeratePhysicalDevices(inst, &n, &phys);
    Dev a = makeDev(phys), b = makeDev(phys);
    int semFd = -1;
    VkSemaphore signal = makeSem(&a, &semFd), wait = makeSem(&b, &semFd);

    enum { SIZE = 1 << 20 };
    int fd = -1;
    Buf ba = makeBuf(&a, SIZE, &fd), bb = makeBuf(&b, SIZE, &fd), out = makeBuf(&b, SIZE, NULL);
    int ok = 1;
    for (uint32_t i = 1; i <= 200; i++) {
        begin(&a); vkCmdFillBuffer(a.cmd, ba.b, 0, VK_WHOLE_SIZE, i * 0x01010101u); submit(&a, VK_NULL_HANDLE, signal);
        begin(&b); VkBufferCopy c = {0, 0, SIZE}; vkCmdCopyBuffer(b.cmd, bb.b, out.b, 1, &c); submit(&b, wait, VK_NULL_HANDLE);
        CHECK(vkQueueWaitIdle(b.queue)); CHECK(vkQueueWaitIdle(a.queue));
        ok &= out.p[0] == (unsigned char)i && out.p[SIZE - 1] == (unsigned char)i;
    }
    result("buffer, 200 rounds", ok); fflush(stdout);

    const Shape shapes[] = {
        {"2D", VK_IMAGE_TYPE_2D, {61, 37, 1}, 1, 1, VK_IMAGE_TILING_OPTIMAL}, {"2D, linear", VK_IMAGE_TYPE_2D, {61, 37, 1}, 1, 1, VK_IMAGE_TILING_LINEAR},
        {"2D array", VK_IMAGE_TYPE_2D, {61, 37, 1}, 5, 1, VK_IMAGE_TILING_OPTIMAL}, {"2D array, mipmapped", VK_IMAGE_TYPE_2D, {61, 37, 1}, 3, 6, VK_IMAGE_TILING_OPTIMAL},
        {"3D", VK_IMAGE_TYPE_3D, {61, 37, 11}, 1, 1, VK_IMAGE_TILING_OPTIMAL}, {"3D, mipmapped", VK_IMAGE_TYPE_3D, {61, 37, 11}, 1, 4, VK_IMAGE_TILING_OPTIMAL}};
    for (size_t k = 0; k < sizeof shapes / sizeof *shapes; k++) {
        const Shape* s = &shapes[k];
        fd = -1;
        VkImage ia = makeImage(&a, s, &fd), ib = makeImage(&b, s, &fd);
        VkBufferImageCopy c[8];
        VkDeviceSize size = 0;
        for (uint32_t l = 0; l < s->levels; l++) {
            c[l] = (VkBufferImageCopy){size, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, s->layers}, {0}, {at(s->size.width, l), at(s->size.height, l), at(s->size.depth, l)}};
            size += (VkDeviceSize)4 * c[l].imageExtent.width * c[l].imageExtent.height * c[l].imageExtent.depth * s->layers;
        }
        Buf in = makeBuf(&a, size, NULL), back = makeBuf(&b, size, NULL);
        for (VkDeviceSize i = 0; i < size; i++) { in.p[i] = (unsigned char)(i * 2654435761u >> 13); }
        begin(&a);
        barrier(&a, ia, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED);
        vkCmdCopyBufferToImage(a.cmd, in.b, ia, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, s->levels, c);
        barrier(&a, ia, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, 0, VK_QUEUE_FAMILY_EXTERNAL);
        submit(&a, VK_NULL_HANDLE, signal);
        begin(&b);
        barrier(&b, ib, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_EXTERNAL, 0);
        vkCmdCopyImageToBuffer(b.cmd, ib, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.b, s->levels, c);
        submit(&b, wait, VK_NULL_HANDLE);
        CHECK(vkQueueWaitIdle(b.queue)); CHECK(vkQueueWaitIdle(a.queue));
        result(s->name, !memcmp(in.p, back.p, size));
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
