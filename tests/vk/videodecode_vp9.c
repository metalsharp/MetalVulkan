/* GPU test: Vulkan Video VP9 decoding (VK_KHR_video_decode_vp9). Macs have no VP9 encoder, so the streams are in
 * videodecode_vp9_data.h: every picture must match a software decoder's, bit for bit, the hidden ones too. The 8-bit stream changes
 * its size at a key frame. A second stream is of 10-bit pictures. A picture without its references must fail its query. */
#include <stdbool.h>
#include "vkcommon.h"
#include "videodecode_vp9_data.h"

#define W 128
#define H 96
#define DPB_SLOTS 9
#define MAX_PICTURES 32

static uint32_t crc32(const uint8_t *data, size_t n)
{
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

static VkImage make_image(struct vkctx *c, VkFormat format, VkImageUsageFlags usage, VkImageView *view)
{
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, VK_IMAGE_CREATE_VIDEO_PROFILE_INDEPENDENT_BIT_KHR, VK_IMAGE_TYPE_2D, format,
                              { W, H, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, usage, VK_SHARING_MODE_EXCLUSIVE,
                              0, NULL, VK_IMAGE_LAYOUT_UNDEFINED };
    VkImage image;
    CHECK(vkCreateImage(c->device, &ici, NULL, &image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(c->device, image, &req);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, vkctx_memory_type(c, req.memoryTypeBits, 0) };
    VkDeviceMemory mem;
    CHECK(vkAllocateMemory(c->device, &mai, NULL, &mem));
    CHECK(vkBindImageMemory(c->device, image, mem, 0));
    VkImageViewUsageCreateInfo vu = { VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, NULL,
                                      usage & (VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR) };
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &vu, 0, image, VK_IMAGE_VIEW_TYPE_2D, format,
                                  { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    CHECK(vkCreateImageView(c->device, &vci, NULL, view));
    return image;
}

static void layout(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src, VkPipelineStageFlags2 dst)
{
    VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, NULL, src, VK_ACCESS_2_MEMORY_WRITE_BIT, dst,
                                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, from, to, VK_QUEUE_FAMILY_IGNORED,
                                VK_QUEUE_FAMILY_IGNORED, image, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 0, NULL, 0, NULL, 1, &b };
    vkCmdPipelineBarrier2(cb, &di);
}

static VkVideoProfileInfoKHR vp9_profile_info(VkVideoDecodeVP9ProfileInfoKHR *vp9, StdVideoVP9Profile std, VkVideoComponentBitDepthFlagsKHR depth)
{
    *vp9 = (VkVideoDecodeVP9ProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_VP9_PROFILE_INFO_KHR, NULL, std };
    return (VkVideoProfileInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, vp9, VK_VIDEO_CODEC_OPERATION_DECODE_VP9_BIT_KHR,
                                    VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, depth, depth };
}

static void run(struct vkctx *c, const char *label, bool is10bit, const struct vp9_picture *pictures, uint32_t count, const uint8_t *stream, size_t stream_size)
{
#define DEV(fn) PFN_##fn p_##fn = (PFN_##fn)vkGetDeviceProcAddr(c->device, #fn); if (!p_##fn) { printf("FAIL: missing " #fn "\n"); failures++; return; }
    DEV(vkCreateVideoSessionKHR) DEV(vkCmdBeginVideoCodingKHR) DEV(vkCmdEndVideoCodingKHR)
    DEV(vkCmdControlVideoCodingKHR) DEV(vkCmdDecodeVideoKHR) DEV(vkDestroyVideoSessionKHR)
    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR getCaps = (PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR)vkGetInstanceProcAddr(c->instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR");

    VkFormat format = is10bit ? VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16 : VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    VkVideoDecodeVP9ProfileInfoKHR vp9_profile;
    VkVideoProfileInfoKHR profile = is10bit ? vp9_profile_info(&vp9_profile, STD_VIDEO_VP9_PROFILE_2, VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR)
                                            : vp9_profile_info(&vp9_profile, STD_VIDEO_VP9_PROFILE_0, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR);
    VkVideoDecodeVP9CapabilitiesKHR vp9_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_VP9_CAPABILITIES_KHR };
    VkVideoDecodeCapabilitiesKHR decode_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, &vp9_caps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &decode_caps };
    EXPECT_EQ("video capabilities", getCaps(c->physical, &profile, &caps), VK_SUCCESS);
    EXPECT_EQ("level 5.1 or above", vp9_caps.maxLevel >= STD_VIDEO_VP9_LEVEL_5_1, 1);
    EXPECT_EQ("at least 9 DPB slots", caps.maxDpbSlots >= 9 && caps.maxActiveReferencePictures >= 3, 1);
    EXPECT_EQ("sizes from 98x66 or less to 4096x2176 or more", caps.minCodedExtent.width <= 98 && caps.minCodedExtent.height <= 66 &&
              caps.maxCodedExtent.width >= 4096 && caps.maxCodedExtent.height >= 2176, 1);
    EXPECT_EQ("std version name", strcmp(caps.stdHeaderVersion.extensionName, VK_STD_VULKAN_VIDEO_CODEC_VP9_DECODE_EXTENSION_NAME), 0);

    VkImageView out_view[MAX_PICTURES], dpb_view[DPB_SLOTS];
    VkImage out_image[MAX_PICTURES], dpb_image[DPB_SLOTS];
    for (uint32_t i = 0; i < count; i++) out_image[i] = make_image(c, format, VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &out_view[i]);
    for (int s = 0; s < DPB_SLOTS; s++) dpb_image[s] = make_image(c, format, VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR, &dpb_view[s]);

    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, VK_BUFFER_CREATE_VIDEO_PROFILE_INDEPENDENT_BIT_KHR, stream_size,
                               VK_BUFFER_USAGE_VIDEO_DECODE_SRC_BIT_KHR, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    struct vkbuf bits = { 0 };
    CHECK(vkCreateBuffer(c->device, &bci, NULL, &bits.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c->device, bits.buffer, &req);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size,
                                 vkctx_memory_type(c, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    CHECK(vkAllocateMemory(c->device, &mai, NULL, &bits.memory));
    CHECK(vkBindBufferMemory(c->device, bits.buffer, bits.memory, 0));
    CHECK(vkMapMemory(c->device, bits.memory, 0, VK_WHOLE_SIZE, 0, &bits.map));
    memcpy(bits.map, stream, stream_size);

    /* VP9 has no session parameters. */
    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, c->queue_family, VK_VIDEO_SESSION_CREATE_INLINE_QUERIES_BIT_KHR,
                                        &profile, format, { W, H }, format, DPB_SLOTS, 3, &caps.stdHeaderVersion };
    VkVideoSessionKHR session;
    CHECK(p_vkCreateVideoSessionKHR(c->device, &sci, NULL, &session));
    VkQueryPoolCreateInfo qci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, &profile, 0, VK_QUERY_TYPE_RESULT_STATUS_ONLY_KHR, MAX_PICTURES + 1, 0 };
    VkQueryPool queries;
    CHECK(vkCreateQueryPool(c->device, &qci, NULL, &queries));

    size_t frame_size = (size_t)W * H * 3 / 2 * (is10bit ? 2 : 1);
    struct vkbuf readback = vkctx_buffer(c, count * frame_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandBuffer cb = vkctx_begin(c);
    vkCmdResetQueryPool(cb, queries, 0, MAX_PICTURES + 1);
    for (uint32_t i = 0; i < count; i++)
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);
    for (int s = 0; s < DPB_SLOTS; s++)
        layout(cb, dpb_image[s], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);
    VkVideoPictureResourceInfoKHR dpb_pics[DPB_SLOTS];
    VkVideoReferenceSlotInfoKHR slots[DPB_SLOTS];
    for (int s = 0; s < DPB_SLOTS; s++) {
        dpb_pics[s] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, dpb_view[s] };
        slots[s] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, NULL, -1, &dpb_pics[s] };
    }
    VkVideoBeginCodingInfoKHR begin = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, session, VK_NULL_HANDLE, DPB_SLOTS, slots };
    p_vkCmdBeginVideoCodingKHR(cb, &begin);
    VkVideoCodingControlInfoKHR reset = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, NULL, VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR };
    p_vkCmdControlVideoCodingKHR(cb, &reset);

    /* Which DPB slot each of the stream's reference frames is in. The last picture is decoded again after a reset, without them. */
    int32_t held[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    StdVideoVP9ColorConfig color = { .BitDepth = is10bit ? 10 : 8, .subsampling_x = 1, .subsampling_y = 1 };
    StdVideoVP9LoopFilter filter = { { 0 } };
    for (uint32_t i = 0; i <= count; i++) {
        const struct vp9_picture *p = &pictures[i < count ? i : count - 1];
        if (i == count) p_vkCmdControlVideoCodingKHR(cb, &reset);
        StdVideoDecodeVP9PictureInfo info = { .profile = vp9_profile.stdProfile, .refresh_frame_flags = p->refresh, .pColorConfig = &color, .pLoopFilter = &filter,
                                              .frame_type = p->key ? STD_VIDEO_VP9_FRAME_TYPE_KEY : STD_VIDEO_VP9_FRAME_TYPE_NON_KEY };
        info.flags.show_frame = p->show;
        /* Every other picture is found by the offset of its header, the rest by the buffer's. */
        uint32_t at = i & 1 ? p->offset : 0;
        VkVideoInlineQueryInfoKHR query = { VK_STRUCTURE_TYPE_VIDEO_INLINE_QUERY_INFO_KHR, NULL, queries, i, 1 };
        VkVideoDecodeVP9PictureInfoKHR vp9_pic = { VK_STRUCTURE_TYPE_VIDEO_DECODE_VP9_PICTURE_INFO_KHR, &query, &info, { -1, -1, -1 },
                                                   at, at + p->compressed_header, at + p->tiles };
        VkVideoReferenceSlotInfoKHR refs[3];
        uint32_t ref_count = 0;
        for (int r = 0; r < 3 && !p->key; r++) {
            int32_t slot = vp9_pic.referenceNameSlotIndices[r] = held[p->refs[r]];
            uint32_t k = 0;
            while (k < ref_count && refs[k].slotIndex != slot) k++;
            if (k < ref_count) continue;
            refs[ref_count] = slots[slot];
            refs[ref_count++].slotIndex = slot;
        }
        int32_t setup = 0;
        for (int r = 0; r < 8; r++) if (held[r] == setup) { setup++; r = -1; }
        for (int r = 0; r < 8; r++) if (p->refresh & (1u << r)) held[r] = setup;
        VkVideoReferenceSlotInfoKHR setup_slot = slots[setup];
        setup_slot.slotIndex = setup;
        VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &vp9_pic, 0, bits.buffer, p->offset - at, at + p->size,
                                    { VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { p->width, p->height }, 0,
                                      i < count ? out_view[i] : dpb_view[setup] }, &setup_slot, ref_count, refs };
        p_vkCmdDecodeVideoKHR(cb, &di);
    }
    VkVideoEndCodingInfoKHR end = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    p_vkCmdEndVideoCodingKHR(cb, &end);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t w = pictures[i].width, h = pictures[i].height;
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
        VkBufferImageCopy regions[2] = {
            { i * frame_size, 0, 0, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { w, h, 1 } },
            { i * frame_size + (size_t)w * h * (is10bit ? 2 : 1), 0, 0, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { w / 2, h / 2, 1 } },
        };
        vkCmdCopyImageToBuffer(cb, out_image[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 2, regions);
    }
    vkctx_submit(c, cb);

    int32_t status[MAX_PICTURES + 1] = { 0 };
    CHECK(vkGetQueryPoolResults(c->device, queries, 0, count + 1, sizeof(status), status, sizeof(status[0]), VK_QUERY_RESULT_WITH_STATUS_BIT_KHR));
    for (uint32_t i = 0; i < count; i++) {
        const struct vp9_picture *p = &pictures[i];
        size_t size = (size_t)p->width * p->height * 3 / 2 * (is10bit ? 2 : 1);
        char name[128];
        snprintf(name, sizeof(name), "%s picture %u (%ux%u, %s)", label, i, p->width, p->height, p->show ? "shown" : "hidden");
        EXPECT_EQ(name, crc32((const uint8_t *)readback.map + i * frame_size, size), p->crc);
        if (status[i] != VK_QUERY_RESULT_STATUS_COMPLETE_KHR) { printf("FAIL: %s: status %d\n", name, status[i]); failures++; }
    }
    EXPECT_EQ("a picture without its references fails", status[count] < 0, 1);
    vkDestroyQueryPool(c->device, queries, NULL);
    p_vkDestroyVideoSessionKHR(c->device, session, NULL);
}

int main(void)
{
    if (!vk_has_extension("VK_KHR_video_decode_vp9")) {
        printf("SKIP: no VP9 decoder\n");
        return 0;
    }
    struct vkctx c;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_video_queue", "VK_KHR_video_decode_queue", "VK_KHR_video_decode_vp9",
                                      "VK_KHR_video_maintenance1" };
    VkPhysicalDeviceVideoDecodeVP9FeaturesKHR vp9 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_DECODE_VP9_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceVideoMaintenance1FeaturesKHR m1 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_MAINTENANCE_1_FEATURES_KHR, &vp9, VK_TRUE };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &m1 };
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    vkctx_init(&c, &f2, de, 5);
    VkPhysicalDeviceVideoDecodeVP9FeaturesKHR has = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_DECODE_VP9_FEATURES_KHR };
    VkPhysicalDeviceFeatures2 has2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &has };
    vkGetPhysicalDeviceFeatures2(c.physical, &has2);
    EXPECT_EQ("videoDecodeVP9", has.videoDecodeVP9, VK_TRUE);
    VkQueueFamilyVideoPropertiesKHR qvideo = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR };
    VkQueueFamilyProperties2 qprops = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, &qvideo };
    uint32_t qcount = 1;
    vkGetPhysicalDeviceQueueFamilyProperties2(c.physical, &qcount, &qprops);
    EXPECT_EQ("queue family 0 decodes VP9", !!(qvideo.videoCodecOperations & VK_VIDEO_CODEC_OPERATION_DECODE_VP9_BIT_KHR), 1);

    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR getCaps = (PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR)vkGetInstanceProcAddr(c.instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR");
    VkVideoDecodeVP9ProfileInfoKHR vp9_profile;
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR };
    VkVideoProfileInfoKHR bad = vp9_profile_info(&vp9_profile, STD_VIDEO_VP9_PROFILE_1, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR);
    EXPECT_EQ("profile 1 isn't supported", getCaps(c.physical, &bad, &caps), VK_ERROR_VIDEO_PROFILE_CODEC_NOT_SUPPORTED_KHR);
    bad = vp9_profile_info(&vp9_profile, STD_VIDEO_VP9_PROFILE_2, VK_VIDEO_COMPONENT_BIT_DEPTH_12_BIT_KHR);
    EXPECT_EQ("nor are 12 bits", getCaps(c.physical, &bad, &caps), VK_ERROR_VIDEO_PROFILE_FORMAT_NOT_SUPPORTED_KHR);

    run(&c, "8-bit", false, vp9_pictures, sizeof(vp9_pictures) / sizeof(vp9_pictures[0]), vp9_stream, sizeof(vp9_stream));
    run(&c, "10-bit", true, vp9_10bit_pictures, sizeof(vp9_10bit_pictures) / sizeof(vp9_10bit_pictures[0]), vp9_10bit_stream, sizeof(vp9_10bit_stream));
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
