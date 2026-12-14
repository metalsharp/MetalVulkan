/* GPU test: Vulkan Video AV1 decoding (VK_KHR_video_decode_av1). Macs have no AV1 encoder, so the stream is in
 * videodecode_av1_data.h: every picture must match a software decoder's, bit for bit, film grain included. It's decoded a second
 * time with a key frame that isn't shown, which replaces seven of the eight reference frames, and then is shown, which Vulkan isn't
 * told: the pictures after it refer to nothing else. Every other picture brings its sequence header inline. */
#include "vkcommon.h"
#include "videodecode_av1_data.h"

#define W AV1_WIDTH
#define H AV1_HEIGHT
#define DPB_SLOTS 10

struct picture {
    StdVideoDecodeAV1PictureInfo info;
    StdVideoAV1TileInfo tiles;
    StdVideoAV1Quantization quantization;
    StdVideoAV1Segmentation segmentation;
    StdVideoAV1LoopFilter loop_filter;
    StdVideoAV1CDEF cdef;
    StdVideoAV1LoopRestoration restoration;
    StdVideoAV1GlobalMotion motion;
    StdVideoAV1FilmGrain grain;
    int32_t refs[7], setup;
    uint32_t size;
    const uint8_t *tile;
};

static void read_pictures(struct picture *pictures)
{
    const uint8_t *at = av1_pictures;
    for (int i = 0; i < AV1_PICTURES; i++) {
        struct picture *p = &pictures[i];
#define TAKE(field) memcpy(&p->field, at, sizeof(p->field)); at += sizeof(p->field)
        TAKE(info); TAKE(tiles); TAKE(quantization); TAKE(segmentation); TAKE(loop_filter); TAKE(cdef); TAKE(restoration); TAKE(motion); TAKE(grain);
        TAKE(refs); TAKE(setup); TAKE(size);
        p->tile = at;
        at += p->size;
        p->tiles.flags.uniform_tile_spacing_flag = 1;
        p->info.pTileInfo = &p->tiles;
        p->info.pQuantization = &p->quantization;
        p->info.pSegmentation = &p->segmentation;
        p->info.pLoopFilter = &p->loop_filter;
        p->info.pCDEF = &p->cdef;
        p->info.pLoopRestoration = &p->restoration;
        p->info.pGlobalMotion = &p->motion;
        p->info.pFilmGrain = &p->grain;
    }
    if ((size_t)(at - av1_pictures) != sizeof(av1_pictures)) { printf("FAIL: the stream's data doesn't fit the structs\n"); failures++; }
}

static uint32_t crc32(const uint8_t *data, size_t n)
{
    uint32_t crc = ~0u;
    for (size_t i = 0; i < n; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

/* ---- Vulkan ---- */

static VkImage make_image(struct vkctx *c, VkFormat format, VkImageUsageFlags usage, VkImageView *view)
{
    /* VK_KHR_video_maintenance1: an image for any profile. */
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, NULL, VK_IMAGE_CREATE_VIDEO_PROFILE_INDEPENDENT_BIT_KHR, VK_IMAGE_TYPE_2D, format,
                              { AV1_WIDTH, AV1_HEIGHT, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, usage, VK_SHARING_MODE_EXCLUSIVE,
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

static void run(struct vkctx *c)
{
    static struct picture pictures[AV1_PICTURES];
    StdVideoAV1SequenceHeader sequence;
    StdVideoAV1ColorConfig color;
    memcpy(&sequence, av1_sequence, sizeof(sequence));
    memcpy(&color, av1_sequence + sizeof(sequence), sizeof(color));
    sequence.pColorConfig = &color;
    sequence.pTimingInfo = NULL;
    read_pictures(pictures);

#define DEV(fn) PFN_##fn p_##fn = (PFN_##fn)vkGetDeviceProcAddr(c->device, #fn); if (!p_##fn) { printf("FAIL: missing " #fn "\n"); failures++; return; }
    DEV(vkCreateVideoSessionKHR) DEV(vkCreateVideoSessionParametersKHR) DEV(vkCmdBeginVideoCodingKHR) DEV(vkCmdEndVideoCodingKHR)
    DEV(vkCmdControlVideoCodingKHR) DEV(vkCmdDecodeVideoKHR) DEV(vkDestroyVideoSessionKHR) DEV(vkDestroyVideoSessionParametersKHR)
    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR getCaps = (PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR)vkGetInstanceProcAddr(c->instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR");

    VkFormat format = VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    VkVideoDecodeAV1ProfileInfoKHR av1_profile = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_PROFILE_INFO_KHR, NULL, STD_VIDEO_AV1_PROFILE_MAIN, VK_TRUE };
    VkVideoProfileInfoKHR profile = { VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, &av1_profile, VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR,
                                      VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR };
    VkVideoDecodeAV1CapabilitiesKHR av1_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_CAPABILITIES_KHR };
    VkVideoDecodeCapabilitiesKHR decode_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, &av1_caps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &decode_caps };
    EXPECT_EQ("video capabilities", getCaps(c->physical, &profile, &caps), VK_SUCCESS);
    EXPECT_EQ("level 5.1 or above", av1_caps.maxLevel >= STD_VIDEO_AV1_LEVEL_5_1, 1);
    EXPECT_EQ("at least 9 DPB slots", caps.maxDpbSlots >= 9 && caps.maxActiveReferencePictures >= 7, 1);
    EXPECT_EQ("std version name", strcmp(caps.stdHeaderVersion.extensionName, VK_STD_VULKAN_VIDEO_CODEC_AV1_DECODE_EXTENSION_NAME), 0);

    /* Film grain is in the output picture only, so the DPB has images of its own. */
    VkImageView out_view[2 * AV1_PICTURES], dpb_view[DPB_SLOTS];
    VkImage out_image[2 * AV1_PICTURES], dpb_image[DPB_SLOTS];
    for (int i = 0; i < 2 * AV1_PICTURES; i++) out_image[i] = make_image(c, format, VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &out_view[i]);
    for (int s = 0; s < DPB_SLOTS; s++) dpb_image[s] = make_image(c, format, VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR, &dpb_view[s]);

    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, VK_BUFFER_CREATE_VIDEO_PROFILE_INDEPENDENT_BIT_KHR, sizeof(av1_pictures),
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
    memcpy(bits.map, av1_pictures, sizeof(av1_pictures));

    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, c->queue_family, VK_VIDEO_SESSION_CREATE_INLINE_SESSION_PARAMETERS_BIT_KHR,
                                        &profile, format, { W, H }, format, DPB_SLOTS, 7, &caps.stdHeaderVersion };
    VkVideoSessionKHR session;
    CHECK(p_vkCreateVideoSessionKHR(c->device, &sci, NULL, &session));
    VkVideoDecodeAV1SessionParametersCreateInfoKHR av1_params = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, &sequence };
    VkVideoSessionParametersCreateInfoKHR pci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, &av1_params, 0, VK_NULL_HANDLE, session };
    VkVideoSessionParametersKHR params;
    CHECK(p_vkCreateVideoSessionParametersKHR(c->device, &pci, NULL, &params));

    size_t frame_size = (size_t)W * H * 3 / 2;
    struct vkbuf readback = vkctx_buffer(c, 2 * AV1_PICTURES * frame_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandBuffer cb = vkctx_begin(c);
    for (int i = 0; i < 2 * AV1_PICTURES; i++)
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);
    for (int s = 0; s < DPB_SLOTS; s++)
        layout(cb, dpb_image[s], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);
    VkVideoPictureResourceInfoKHR dpb_pics[DPB_SLOTS];
    StdVideoDecodeAV1ReferenceInfo ref_std[DPB_SLOTS];
    VkVideoDecodeAV1DpbSlotInfoKHR ref_av1[DPB_SLOTS];
    VkVideoReferenceSlotInfoKHR slots[DPB_SLOTS];
    memset(ref_std, 0, sizeof(ref_std));
    for (int s = 0; s < DPB_SLOTS; s++) {
        dpb_pics[s] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, dpb_view[s] };
        ref_av1[s] = (VkVideoDecodeAV1DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_DPB_SLOT_INFO_KHR, NULL, &ref_std[s] };
        slots[s] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &ref_av1[s], -1, &dpb_pics[s] };
    }
    VkVideoBeginCodingInfoKHR begin = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, session, params, DPB_SLOTS, slots };
    p_vkCmdBeginVideoCodingKHR(cb, &begin);
    VkVideoCodingControlInfoKHR reset = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, NULL, VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR };
    p_vkCmdControlVideoCodingKHR(cb, &reset);
    for (int i = 0; i < 2 * AV1_PICTURES; i++) {
        struct picture *p = &pictures[i % AV1_PICTURES];
        StdVideoDecodeAV1PictureInfo info = p->info;
        if (i == AV1_PICTURES) info.refresh_frame_flags = 0x7F;      /* A key frame that isn't shown keeps the eighth. */
        VkVideoReferenceSlotInfoKHR refs[7];
        uint32_t ref_count = 0;
        VkVideoDecodeAV1InlineSessionParametersInfoKHR inline_params = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_INLINE_SESSION_PARAMETERS_INFO_KHR, NULL, &sequence };
        uint32_t tile_offset = 0;
        VkVideoDecodeAV1PictureInfoKHR av1_pic = { VK_STRUCTURE_TYPE_VIDEO_DECODE_AV1_PICTURE_INFO_KHR, (i & 1) ? &inline_params : NULL, &info, { 0 }, 0, 1, &tile_offset, &p->size };
        for (int r = 0; r < 7; r++) {
            int32_t slot = av1_pic.referenceNameSlotIndices[r] = p->info.frame_type == STD_VIDEO_AV1_FRAME_TYPE_KEY ? -1 : p->refs[r];
            uint32_t k = 0;
            while (k < ref_count && refs[k].slotIndex != slot) k++;
            if (slot < 0 || k < ref_count) continue;
            refs[ref_count] = slots[slot];
            refs[ref_count++].slotIndex = slot;
        }
        VkVideoReferenceSlotInfoKHR setup_slot = slots[p->setup];
        setup_slot.slotIndex = p->setup;
        VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &av1_pic, 0, bits.buffer, (VkDeviceSize)(p->tile - av1_pictures), p->size,
                                    { VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, out_view[i] }, &setup_slot, ref_count, refs };
        p_vkCmdDecodeVideoKHR(cb, &di);
    }
    VkVideoEndCodingInfoKHR end = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    p_vkCmdEndVideoCodingKHR(cb, &end);
    for (int i = 0; i < 2 * AV1_PICTURES; i++) {
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
        VkBufferImageCopy regions[2] = {
            { i * frame_size, 0, 0, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } },
            { i * frame_size + W * H, 0, 0, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W / 2, H / 2, 1 } },
        };
        vkCmdCopyImageToBuffer(cb, out_image[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 2, regions);
    }
    vkctx_submit(c, cb);

    /* The stream is one group of pictures, so a picture's order hint is its place in display order. */
    for (int i = 0; i < 2 * AV1_PICTURES; i++) {
        int frame = pictures[i % AV1_PICTURES].info.OrderHint;
        char name[128];
        snprintf(name, sizeof(name), "%s picture %d (frame %d)", i < AV1_PICTURES ? "shown key frame," : "hidden key frame,", i % AV1_PICTURES, frame);
        EXPECT_EQ(name, crc32((const uint8_t *)readback.map + i * frame_size, frame_size), av1_frames[frame]);
    }
    p_vkDestroyVideoSessionParametersKHR(c->device, params, NULL);
    p_vkDestroyVideoSessionKHR(c->device, session, NULL);
}

int main(void)
{
    if (!vk_has_extension("VK_KHR_video_decode_av1")) {
        printf("SKIP: this GPU does not decode AV1 (M3 and later do)\n");
        return 0;
    }
    struct vkctx c;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_video_queue", "VK_KHR_video_decode_queue", "VK_KHR_video_decode_av1",
                                      "VK_KHR_video_maintenance1", "VK_KHR_video_maintenance2" };
    VkPhysicalDeviceVideoMaintenance2FeaturesKHR m2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_MAINTENANCE_2_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceVideoMaintenance1FeaturesKHR m1 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_MAINTENANCE_1_FEATURES_KHR, &m2, VK_TRUE };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &m1 };
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    vkctx_init(&c, &f2, de, 6);
    VkQueueFamilyVideoPropertiesKHR qvideo = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR };
    VkQueueFamilyProperties2 qprops = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, &qvideo };
    uint32_t qcount = 1;
    vkGetPhysicalDeviceQueueFamilyProperties2(c.physical, &qcount, &qprops);
    EXPECT_EQ("queue family 0 decodes AV1", !!(qvideo.videoCodecOperations & VK_VIDEO_CODEC_OPERATION_DECODE_AV1_BIT_KHR), 1);
    run(&c);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
