/* GPU test: MetalFX's denoised scaler (VkMetalFXScaleInfoMVK) with a sparse color image, as RTX Remix's sparse
 * rendering gives DLSS Ray Reconstruction: only some pixels are sampled each frame, those with the light of the rest
 * too. MetalFX alone takes them for fireflies and the picture goes dark; with VK_METALFX_SCALE_SPARSE_COLOR_BIT_MVK
 * it has to keep its brightness, whatever share is sampled, and the textures' detail. A rare sample hundreds of times
 * or thousands of times as bright as the rest, or infinitely, as path tracers have, must not leave a spot (Portal with RTX was full of them). */
#include "vkcommon.h"
#include <math.h>
#include <string.h>
#include "../../dxvk/src/dxvk/mvk_metalfx.h"

#define W 480u
#define H 270u
#define FRAMES 40

enum { COLOR, DEPTH, MOTION, DIFFUSE, SPECULAR, NORMALS, ROUGHNESS, INPUTS, OUTPUT = INPUTS, IMAGES };

static struct { VkFormat format; uint32_t bytes; int slot; } kinds[IMAGES] = {
    { VK_FORMAT_R16G16B16A16_SFLOAT, 8, VK_METALFX_IMAGE_COLOR_MVK },
    { VK_FORMAT_R32_SFLOAT, 4, VK_METALFX_IMAGE_DEPTH_MVK },
    { VK_FORMAT_R16G16_SFLOAT, 4, VK_METALFX_IMAGE_MOTION_MVK },
    { VK_FORMAT_R8G8B8A8_UNORM, 4, VK_METALFX_IMAGE_DIFFUSE_ALBEDO_MVK },
    { VK_FORMAT_R8G8B8A8_UNORM, 4, VK_METALFX_IMAGE_SPECULAR_ALBEDO_MVK },
    { VK_FORMAT_R16G16B16A16_SFLOAT, 8, VK_METALFX_IMAGE_NORMALS_MVK },
    { VK_FORMAT_R8_UNORM, 1, VK_METALFX_IMAGE_ROUGHNESS_MVK },
    { VK_FORMAT_R16G16B16A16_SFLOAT, 8, VK_METALFX_IMAGE_OUTPUT_MVK },
};

static uint16_t half(float f)
{
    _Float16 h = (_Float16)f; uint16_t u; memcpy(&u, &h, 2); return u;
}
static float unhalf(uint16_t u)
{
    _Float16 h; memcpy(&h, &u, 2); return (float)h;
}

/* Two textures side by side, each lit alike. */
static float albedo(uint32_t x) { return x < W / 2 ? 0.2f : 0.8f; }

static int old_barrier;

static void barrier(VkCommandBuffer cb, const void *next)
{
    if (old_barrier)
    {
        VkMemoryBarrier m = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, next };
        m.srcAccessMask = m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &m, 0, NULL, 0, NULL);
        return;
    }
    VkMemoryBarrier2 mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = mb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    mb.srcAccessMask = mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, next };
    di.memoryBarrierCount = 1; di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cb, &di);
}

/* The mean brightness of each texture's half of the output after FRAMES frames with that share of pixels sampled, one in
 * 5000 of the samples that many times as bright; returns the share of pixels 1.5 times as bright as they should be. */
static float run(struct vkctx *c, uint64_t scaler, float share, uint32_t bright, uint32_t flags, float mean[2])
{
    VkImage img[IMAGES]; struct vkbuf buf[IMAGES];
    VkDeviceSize size[IMAGES];
    for (int i = 0; i < IMAGES; i++)
    {
        uint32_t w = i == OUTPUT ? W * 2 : W, h = i == OUTPUT ? H * 2 : H;
        img[i] = vkctx_image(c, kinds[i].format, w, h, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT).image;
        size[i] = (VkDeviceSize)w * h * kinds[i].bytes;
        buf[i] = vkctx_buffer(c, size[i], VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        memset(buf[i].map, 0, size[i]);
    }
    for (uint32_t i = 0; i < W * H; i++)
    {
        uint8_t a = (uint8_t)lroundf(albedo(i % W) * 255);
        ((float *)buf[DEPTH].map)[i] = 0.5f;
        memset((uint8_t *)buf[DIFFUSE].map + i * 4, a, 3);
        ((uint16_t *)buf[NORMALS].map)[i * 4 + 2] = half(1);
        ((uint8_t *)buf[ROUGHNESS].map)[i] = 255;
    }
    uint32_t seed = 1;
    for (int f = 0; f < FRAMES; f++)
    {
        for (uint32_t i = 0; i < W * H; i++)
        {
            seed = seed * 1664525u + 1013904223u;
            float light = (float)(seed >> 8) / 16777216.f < share ? 1 / share : 0;
            if (light > 0 && bright) { seed = seed * 1664525u + 1013904223u; if ((seed >> 8) % 5000 == 0) light *= bright; }
            for (int k = 0; k < 3; k++) ((uint16_t *)buf[COLOR].map)[i * 4 + k] = half(light * albedo(i % W));
        }
        VkCommandBuffer cb = vkctx_begin(c);
        for (int i = 0; i < IMAGES; i++)
        {
            VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
            b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            b.oldLayout = f ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED; b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.image = img[i]; b.subresourceRange = (VkImageSubresourceRange){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
            if (i == OUTPUT) continue;
            VkBufferImageCopy r = { 0 }; r.imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            r.imageExtent = (VkExtent3D){ W, H, 1 };
            vkCmdCopyBufferToImage(cb, buf[i].buffer, img[i], VK_IMAGE_LAYOUT_GENERAL, 1, &r);
        }
        VkMetalFXScaleInfoMVK s = { VK_STRUCTURE_TYPE_METALFX_SCALE_INFO_MVK };
        s.scalerId = scaler; s.scalerType = VK_METALFX_SCALER_TYPE_DENOISED_MVK;
        s.flags = flags | (f ? 0 : VK_METALFX_SCALE_RESET_BIT_MVK);
        for (int i = 0; i < IMAGES; i++) s.images[kinds[i].slot] = img[i];
        s.motionVectorScaleX = s.motionVectorScaleY = 1; s.preExposure = 1;
        for (int i = 0; i < 4; i++) s.worldToViewMatrix[i * 5] = 1;
        s.viewToClipMatrix[0] = 1; s.viewToClipMatrix[5] = (float)W / H; s.viewToClipMatrix[10] = 1.001f;
        s.viewToClipMatrix[11] = 1; s.viewToClipMatrix[14] = -0.1f;
        barrier(cb, &s);
        barrier(cb, NULL);
        if (f == FRAMES - 1)
        {
            VkBufferImageCopy r = { 0 }; r.imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            r.imageExtent = (VkExtent3D){ W * 2, H * 2, 1 };
            vkCmdCopyImageToBuffer(cb, img[OUTPUT], VK_IMAGE_LAYOUT_GENERAL, buf[OUTPUT].buffer, 1, &r);
        }
        vkctx_submit(c, cb);
    }
    double sum[2] = { 0, 0 }; const uint16_t *px = buf[OUTPUT].map;
    const uint32_t edge = 40;   /* away from the borders and the seam between the textures */
    uint32_t n = 0, spots = 0;
    for (uint32_t y = edge; y < H * 2 - edge; y++)
        for (uint32_t x = edge; x < W - edge; x++, n++)
            for (int k = 0; k < 2; k++) 
            {
                float v = unhalf(px[(y * W * 2 + x + k * W) * 4 + 1]);
                sum[k] += v; spots += v > albedo(k * W / 2) * 1.5f;
            }
    for (int k = 0; k < 2; k++) mean[k] = (float)(sum[k] / n);
    return (float)spots / (2 * n);
}

int main(void)
{
    struct vkctx c;
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13 };
    static const char *const de[] = { "VK_KHR_portability_subset" };
    vkctx_init(&c, &f2, de, 1);
    VkPhysicalDeviceDriverProperties dp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &dp };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    if (!strstr(dp.driverInfo, VK_MVK_METALFX_DENOISED_DRIVER_INFO)) { printf("SKIP: no MetalFX denoised scaler\n"); return 0; }

    static const float shares[] = { 1, 0.35f, 0.1f };
    float want[2] = { 0, 0 };
    for (int i = 0; i < 3; i++)
    {
        float got[2];
        run(&c, 100 + i, shares[i], 0, VK_METALFX_SCALE_SPARSE_COLOR_BIT_MVK, got);
        printf("  %3.0f%% of the pixels: %.3f and %.3f\n", shares[i] * 100, got[0], got[1]);
        if (!i) { want[0] = albedo(0); want[1] = albedo(W - 1); }
        for (int k = 0; k < 2; k++)
            if (!(fabsf(got[k] - want[k]) <= want[k] * 0.1f)) { printf("  expected %.3f\n", want[k]); failures++; }
    }
    static const uint32_t bright[] = { 300, 5000, 50000 };   /* the last is past what the color image holds */
    for (int i = 0; i < 3; i++)
    {
        float got[2], spots = run(&c, 300 + i, 0.35f, bright[i], VK_METALFX_SCALE_SPARSE_COLOR_BIT_MVK, got);
        printf("  rare samples %u times as bright: %.3f and %.3f, spots on %.3f%% of the picture\n", bright[i], got[0], got[1], spots * 100);
        if (!(spots < 0.0005f) || !(fabsf(got[0] - want[0]) <= want[0] * 0.1f) || !(fabsf(got[1] - want[1]) <= want[1] * 0.1f))
        {
            printf("  expected %.3f and %.3f, and spots under 0.05%%\n", want[0], want[1]); failures++;
        }
    }
    /* The same scale in the pNext chain of a VkMemoryBarrier of vkCmdPipelineBarrier, for devices without the newer one
     * (DOOM Eternal's): the picture has to be as bright. */
    {
        float got[2];
        old_barrier = 1;
        run(&c, 400, 1, 0, VK_METALFX_SCALE_SPARSE_COLOR_BIT_MVK, got);
        old_barrier = 0;
        printf("  through vkCmdPipelineBarrier: %.3f and %.3f\n", got[0], got[1]);
        for (int k = 0; k < 2; k++)
            if (!(fabsf(got[k] - want[k]) <= want[k] * 0.1f)) { printf("  expected %.3f\n", want[k]); failures++; }
    }
    if (getenv("METALFXSPARSE_PLAIN"))
    {
        float got[2]; run(&c, 200, 0.1f, 0, 0, got); printf("  10%% without the flag: %.3f and %.3f\n", got[0], got[1]);
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
