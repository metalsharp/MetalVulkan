/* GPU test: MetalFX's frame interpolator with a UI (VkMetalFXFrameInterpolationInfoMVK), given what DLSS Frame Generation
 * gets. The frame made between two presented ones has to look like them. The presented frame has the UI, and behind a
 * menu a scene that was darkened after the frame without UI was kept, as Unreal has it.
 *   metalfxui [all]    all: the other ways to give the images too, whose results aren't checked */
#include "vkcommon.h"
#include <math.h>
#include <string.h>
#include "../../dxvk/src/dxvk/mvk_metalfx.h"

#define W 1280u
#define H 720u
#define FRAMES 6
#define SPEED 8     /* pixels a frame */

enum { HUDLESS, UI, PRESENTED, DEPTH, MOTION, OUTPUT, IMAGES };

static const VkFormat formats[IMAGES] = {
    VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM,
    VK_FORMAT_R32_SFLOAT, VK_FORMAT_R16G16_SFLOAT, VK_FORMAT_B8G8R8A8_UNORM,
};

static const struct { const char *name; int color, ui, composited; } ways[] = {
    { "frame without UI, presented frame as composited UI", HUDLESS, PRESENTED, 1 },
    { "presented frame alone", PRESENTED, -1, 0 },
    { "frame without UI, the UI's own image", HUDLESS, UI, 0 },
    { "presented frame, the UI's own image as composited UI", PRESENTED, UI, 1 },
};

static uint32_t gray(uint32_t v) { return 0xff000000u | v * 0x10101u; }
static uint32_t scene(uint32_t x, uint32_t y) { return 90 + 60 * ((x / 32 + y / 32) & 1) + (x * 7 + y * 13) % 24; }
static uint32_t widget(uint32_t x, uint32_t y) { return 200 + 40 * ((x / 8 + y / 8) & 1); }
static int in_widget(uint32_t x, uint32_t y, int more)
{
    return (int)x >= 500 - more && (int)x < 780 + more && (int)y >= 260 - more && (int)y < 460 + more;
}

static void barrier(VkCommandBuffer cb, const void *next)
{
    VkMemoryBarrier2 mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = mb.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    mb.srcAccessMask = mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, next };
    di.memoryBarrierCount = 1; di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cb, &di);
}

int main(int argc, char **argv)
{
    int all = argc > 1 && !strcmp(argv[1], "all");
    struct vkctx c;
    VkPhysicalDeviceVulkan13Features f13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    f13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f13 };
    vkctx_init(&c, &f2, NULL, 0);
    VkPhysicalDeviceDriverProperties dp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &dp };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    if (!strstr(dp.driverInfo, VK_MVK_METALFX_INTERPOLATION_DRIVER_INFO)) { printf("SKIP: no MetalFX frame interpolator\n"); return 0; }

    struct vkimg img[IMAGES]; struct vkbuf buf[IMAGES];
    for (int i = 0; i < IMAGES; i++)
    {
        img[i] = vkctx_image(&c, formats[i], W, H, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                             VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        buf[i] = vkctx_buffer(&c, W * H * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }
    VkBufferImageCopy region = { 0 };
    region.imageSubresource = (VkImageSubresourceLayers){ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = (VkExtent3D){ W, H, 1 };

    for (int way = 0; way < (all ? 4 : 2); way++)
    for (int menu = 0; menu < 2; menu++)
    {
        double scene_off = 0, widget_off = 0;
        uint32_t scene_count = 0, widget_count = 0;
        for (uint32_t f = 0; f < FRAMES; f++)
        {
            for (uint32_t y = 0; y < H; y++)
                for (uint32_t x = 0; x < W; x++)
                {
                    uint32_t i = y * W + x, s = scene(x + f * SPEED, y);
                    int w = in_widget(x, y, 0);
                    ((uint32_t *)buf[HUDLESS].map)[i] = gray(s);
                    ((uint32_t *)buf[PRESENTED].map)[i] = gray(w ? widget(x, y) : menu ? s * 3 / 10 : s);
                    ((uint32_t *)buf[UI].map)[i] = w ? gray(widget(x, y)) : 0;
                    ((float *)buf[DEPTH].map)[i] = 0.5f;
                    ((_Float16 *)buf[MOTION].map)[i * 2] = SPEED;
                    ((_Float16 *)buf[MOTION].map)[i * 2 + 1] = 0;
                }
            VkCommandBuffer cb = vkctx_begin(&c);
            for (int i = 0; i < IMAGES; i++)
            {
                vkctx_barrier(cb, img[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
                if (i != OUTPUT) vkCmdCopyBufferToImage(cb, buf[i].buffer, img[i].image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
            }
            VkMetalFXFrameInterpolationInfoMVK fi = { VK_STRUCTURE_TYPE_METALFX_FRAME_INTERPOLATION_INFO_MVK };
            fi.deltaTime = 1 / 60.f; fi.nearPlane = 0.1f; fi.farPlane = 1000; fi.fieldOfView = 60; fi.aspectRatio = (float)W / H;
            fi.uiComposited = ways[way].composited;
            VkMetalFXScaleInfoMVK s = { VK_STRUCTURE_TYPE_METALFX_SCALE_INFO_MVK, &fi };
            s.scalerId = 100 + way * 2 + menu; s.scalerType = VK_METALFX_SCALER_TYPE_FRAME_INTERPOLATION_MVK;
            s.flags = f ? 0 : VK_METALFX_SCALE_RESET_BIT_MVK;
            s.motionVectorScaleX = s.motionVectorScaleY = 1;
            s.images[VK_METALFX_IMAGE_COLOR_MVK] = img[ways[way].color].image;
            if (ways[way].ui >= 0) s.images[VK_METALFX_IMAGE_UI_MVK] = img[ways[way].ui].image;
            s.images[VK_METALFX_IMAGE_DEPTH_MVK] = img[DEPTH].image;
            s.images[VK_METALFX_IMAGE_MOTION_MVK] = img[MOTION].image;
            s.images[VK_METALFX_IMAGE_OUTPUT_MVK] = img[OUTPUT].image;
            barrier(cb, &s);
            barrier(cb, NULL);
            vkCmdCopyImageToBuffer(cb, img[OUTPUT].image, VK_IMAGE_LAYOUT_GENERAL, buf[OUTPUT].buffer, 1, &region);
            vkctx_submit(&c, cb);
            if (f < 2) continue;
            /* The scene is where it was half a frame ago. The edges of the picture and of the UI don't count. */
            const uint8_t *px = buf[OUTPUT].map;
            for (uint32_t y = 40; y < H - 40; y++)
                for (uint32_t x = 40; x < W - 40; x++)
                {
                    double got = px[(y * W + x) * 4];
                    uint32_t lit = scene(x + f * SPEED - SPEED / 2, y);
                    if (in_widget(x, y, -10)) { widget_off += fabs(got - widget(x, y)); widget_count++; }
                    else if (!in_widget(x, y, 20)) { scene_off += fabs(got - (menu ? lit * 3 / 10 : lit)); scene_count++; }
                }
        }
        scene_off /= scene_count; widget_off /= widget_count;
        printf("  %s, %s: the scene is off by %.1f of 255, the UI by %.1f\n", ways[way].name, menu ? "a menu" : "no menu", scene_off, widget_off);
        if (way < 2 && (scene_off > 8 || widget_off > 8)) failures++;
    }
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures != 0;
}
