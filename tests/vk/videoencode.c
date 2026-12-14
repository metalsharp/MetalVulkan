/* GPU test: Vulkan Video H.264 and H.265 encoding (VK_KHR_video_encode_queue, VK_KHR_video_encode_h264,
 * VK_KHR_video_encode_h265). Encodes moving test frames, decodes the result with VideoToolbox using the parameter sets
 * vkGetEncodedVideoSessionParametersKHR returns, and compares each picture with its frame. Besides a key frame and
 * pictures that refer to the one before, it has one that skips a picture, one whose buffer range is too small, and one
 * that refers to the picture before that. Also checks the feedback queries: H.264's are active queries, also copied on the
 * GPU, and H.265's are inline ones (VK_KHR_video_maintenance1). */
// LDFLAGS: -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation
#include "vkcommon.h"
#include <math.h>
#include <VideoToolbox/VideoToolbox.h>

#define W 256
#define H 128
#define PICTURES 7
#define FAILING 5            /* The picture whose buffer range is too small */
#define SLOTS 3
#define RANGE 65536

static const int reference[PICTURES] = { -1, 0, 1, 1, 3, 4, 4 };     /* The picture each refers to */
static const int slot_of[PICTURES] = { 0, 1, 2, 0, 1, 2, 2 };

static uint8_t frame_y(int t, int x, int y)
{
    double v = 120 + 50 * sin((x + 4 * t) / 13.0) + 30 * cos((y - 3 * t) / 9.0);
    if (x >= 40 + 6 * t && x < 90 + 6 * t && y >= 30 && y < 80) v = 220;   /* a moving box */
    return (uint8_t)fmax(16, fmin(235, v));
}
static uint8_t frame_cb(int t, int x, int y) { return (uint8_t)(128 + 40 * sin((x + y + 5 * t) / 17.0)); }
static uint8_t frame_cr(int t, int x, int y) { return (uint8_t)(128 + 40 * cos((x - y + 3 * t) / 11.0)); }

/* ---- Decoding with VideoToolbox ---- */

struct decoded { int count; double luma, chroma; int t; };

static void decoded_frame(void *refcon, void *source, OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef pb, CMTime pts, CMTime duration)
{
    struct decoded *d = refcon;
    if (status != noErr || !pb) { printf("VideoToolbox could not decode frame %d: %d\n", d->t, (int)status); return; }
    CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    const uint8_t *py = CVPixelBufferGetBaseAddressOfPlane(pb, 0), *pc = CVPixelBufferGetBaseAddressOfPlane(pb, 1);
    size_t sy = CVPixelBufferGetBytesPerRowOfPlane(pb, 0), sc = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
    double dy = 0, dc = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) dy += fabs((double)py[y * sy + x] - frame_y(d->t, x, y));
    for (int y = 0; y < H / 2; y++)
        for (int x = 0; x < W / 2; x++)
            dc += fabs((double)pc[y * sc + 2 * x] - frame_cb(d->t, x, y)) + fabs((double)pc[y * sc + 2 * x + 1] - frame_cr(d->t, x, y));
    CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    d->luma = dy / (W * H);
    d->chroma = dc / (W * H / 2);
    d->count++;
}

/* Splits NAL units with start codes. */
static int split(const uint8_t *data, size_t n, const uint8_t *nal[], size_t size[], int max)
{
    int count = 0;
    for (size_t i = 0; i + 3 <= n; i++) {
        if (data[i] || data[i + 1] || data[i + 2] != 1) continue;
        if (count) { size_t end = i; while (end && !data[end - 1]) end--; size[count - 1] = end - (nal[count - 1] - data); }
        if (count == max) return count;
        nal[count++] = data + i + 3;
        size[count - 1] = n - (i + 3);
        i += 2;
    }
    return count;
}

/* ---- Vulkan ---- */

static VkImage make_image(struct vkctx *c, const void *profiles, VkImageUsageFlags usage, VkImageView *view)
{
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, profiles, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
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
                                      usage & (VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR) };
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &vu, 0, image, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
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

static void test_codec(struct vkctx *c, int h265)
{
    const char *codec = h265 ? "H.265" : "H.264";
    char name[128];
#define NAME(...) (snprintf(name, sizeof(name), __VA_ARGS__), name)
#define DEV(fn) PFN_##fn p_##fn = (PFN_##fn)vkGetDeviceProcAddr(c->device, #fn); if (!p_##fn) { printf("missing " #fn "\n"); failures++; return; }
#define INST(fn) PFN_##fn p_##fn = (PFN_##fn)vkGetInstanceProcAddr(c->instance, #fn); if (!p_##fn) { printf("missing " #fn "\n"); failures++; return; }
    INST(vkGetPhysicalDeviceVideoCapabilitiesKHR) INST(vkGetPhysicalDeviceVideoFormatPropertiesKHR)
    INST(vkGetPhysicalDeviceVideoEncodeQualityLevelPropertiesKHR)
    DEV(vkCreateVideoSessionKHR) DEV(vkCreateVideoSessionParametersKHR) DEV(vkGetEncodedVideoSessionParametersKHR)
    DEV(vkCmdBeginVideoCodingKHR) DEV(vkCmdEndVideoCodingKHR) DEV(vkCmdControlVideoCodingKHR) DEV(vkCmdEncodeVideoKHR)
    DEV(vkDestroyVideoSessionKHR) DEV(vkDestroyVideoSessionParametersKHR)

    VkVideoEncodeH264ProfileInfoKHR h264_profile = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_PROFILE_INFO_KHR, NULL, STD_VIDEO_H264_PROFILE_IDC_HIGH };
    VkVideoEncodeH265ProfileInfoKHR h265_profile = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_PROFILE_INFO_KHR, NULL, STD_VIDEO_H265_PROFILE_IDC_MAIN };
    VkVideoProfileInfoKHR profile = { VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, h265 ? (void *)&h265_profile : (void *)&h264_profile,
                                      h265 ? VK_VIDEO_CODEC_OPERATION_ENCODE_H265_BIT_KHR : VK_VIDEO_CODEC_OPERATION_ENCODE_H264_BIT_KHR,
                                      VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR };
    VkVideoProfileListInfoKHR profiles = { VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, NULL, 1, &profile };

    /* Queries */
    VkQueueFamilyVideoPropertiesKHR qvideo = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR };
    VkQueueFamilyProperties2 qprops = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, &qvideo };
    uint32_t qcount = 1;
    vkGetPhysicalDeviceQueueFamilyProperties2(c->physical, &qcount, &qprops);
    EXPECT_EQ("queue family 0 video encode", !!(qprops.queueFamilyProperties.queueFlags & VK_QUEUE_VIDEO_ENCODE_BIT_KHR), 1);
    EXPECT_EQ(NAME("queue family 0 encodes %s", codec), !!(qvideo.videoCodecOperations & profile.videoCodecOperation), 1);
    VkVideoEncodeH264CapabilitiesKHR h264_caps = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_CAPABILITIES_KHR };
    VkVideoEncodeH265CapabilitiesKHR h265_caps = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_CAPABILITIES_KHR };
    VkVideoEncodeCapabilitiesKHR encode_caps = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_CAPABILITIES_KHR, h265 ? (void *)&h265_caps : (void *)&h264_caps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &encode_caps };
    EXPECT_EQ(NAME("%s capabilities", codec), p_vkGetPhysicalDeviceVideoCapabilitiesKHR(c->physical, &profile, &caps), VK_SUCCESS);
    EXPECT_EQ(NAME("%s constant QP", codec), !!(encode_caps.rateControlModes & VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR), 1);
    EXPECT_EQ(NAME("%s P references", codec), h265 ? h265_caps.maxPPictureL0ReferenceCount : h264_caps.maxPPictureL0ReferenceCount, 1);
    VkPhysicalDeviceVideoFormatInfoKHR format_info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR, &profiles, VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR };
    VkVideoFormatPropertiesKHR format = { VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR };
    uint32_t format_count = 1;
    p_vkGetPhysicalDeviceVideoFormatPropertiesKHR(c->physical, &format_info, &format_count, &format);
    EXPECT_EQ(NAME("%s source format", codec), format.format, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM);
    VkPhysicalDeviceVideoEncodeQualityLevelInfoKHR level_info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_ENCODE_QUALITY_LEVEL_INFO_KHR, NULL, &profile, 0 };
    VkVideoEncodeQualityLevelPropertiesKHR level = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_QUALITY_LEVEL_PROPERTIES_KHR };
    EXPECT_EQ(NAME("%s quality level", codec), p_vkGetPhysicalDeviceVideoEncodeQualityLevelPropertiesKHR(c->physical, &level_info, &level), VK_SUCCESS);

    /* Session and parameter sets */
    VkExtensionProperties std_version = { VK_STD_VULKAN_VIDEO_CODEC_H264_ENCODE_EXTENSION_NAME, VK_STD_VULKAN_VIDEO_CODEC_H264_ENCODE_SPEC_VERSION };
    if (h265) std_version = (VkExtensionProperties){ VK_STD_VULKAN_VIDEO_CODEC_H265_ENCODE_EXTENSION_NAME, VK_STD_VULKAN_VIDEO_CODEC_H265_ENCODE_SPEC_VERSION };
    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, c->queue_family,
                                        h265 ? VK_VIDEO_SESSION_CREATE_INLINE_QUERIES_BIT_KHR : 0, &profile,
                                        VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, { W, H }, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, SLOTS, 1, &std_version };
    VkVideoSessionKHR session;
    CHECK(p_vkCreateVideoSessionKHR(c->device, &sci, NULL, &session));

    StdVideoH264SequenceParameterSet sps4 = { 0 };
    sps4.flags.frame_mbs_only_flag = 1;
    sps4.flags.direct_8x8_inference_flag = 1;
    sps4.profile_idc = STD_VIDEO_H264_PROFILE_IDC_HIGH;
    sps4.level_idc = STD_VIDEO_H264_LEVEL_IDC_4_0;
    sps4.chroma_format_idc = STD_VIDEO_H264_CHROMA_FORMAT_IDC_420;
    sps4.log2_max_frame_num_minus4 = 4;
    sps4.pic_order_cnt_type = STD_VIDEO_H264_POC_TYPE_0;
    sps4.log2_max_pic_order_cnt_lsb_minus4 = 4;
    sps4.max_num_ref_frames = SLOTS - 1;
    sps4.pic_width_in_mbs_minus1 = W / 16 - 1;
    sps4.pic_height_in_map_units_minus1 = H / 16 - 1;
    StdVideoH264PictureParameterSet pps4 = { 0 };
    pps4.flags.entropy_coding_mode_flag = 1;
    pps4.flags.transform_8x8_mode_flag = 1;
    pps4.flags.deblocking_filter_control_present_flag = 1;
    VkVideoEncodeH264SessionParametersAddInfoKHR add4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_ADD_INFO_KHR, NULL, 1, &sps4, 1, &pps4 };
    VkVideoEncodeH264SessionParametersCreateInfoKHR params4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 1, 1, &add4 };

    StdVideoH265ProfileTierLevel ptl = { { .general_progressive_source_flag = 1, .general_frame_only_constraint_flag = 1 },
                                         STD_VIDEO_H265_PROFILE_IDC_MAIN, STD_VIDEO_H265_LEVEL_IDC_4_0 };
    StdVideoH265DecPicBufMgr dpbm = { { 0 }, { SLOTS - 1 }, { 0 } };
    StdVideoH265VideoParameterSet vps5 = { 0 };
    vps5.flags.vps_temporal_id_nesting_flag = 1;
    vps5.pDecPicBufMgr = &dpbm;
    vps5.pProfileTierLevel = &ptl;
    StdVideoH265SequenceParameterSet sps5 = { 0 };
    sps5.flags.sps_temporal_id_nesting_flag = 1;
    sps5.flags.sample_adaptive_offset_enabled_flag = 1;
    sps5.chroma_format_idc = STD_VIDEO_H265_CHROMA_FORMAT_IDC_420;
    sps5.pic_width_in_luma_samples = W;
    sps5.pic_height_in_luma_samples = H;
    sps5.log2_max_pic_order_cnt_lsb_minus4 = 4;
    sps5.log2_diff_max_min_luma_coding_block_size = 3;
    sps5.log2_diff_max_min_luma_transform_block_size = 3;
    sps5.pProfileTierLevel = &ptl;
    sps5.pDecPicBufMgr = &dpbm;
    StdVideoH265PictureParameterSet pps5 = { 0 };
    pps5.flags.cu_qp_delta_enabled_flag = 1;
    VkVideoEncodeH265SessionParametersAddInfoKHR add5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_SESSION_PARAMETERS_ADD_INFO_KHR, NULL, 1, &vps5, 1, &sps5, 1, &pps5 };
    VkVideoEncodeH265SessionParametersCreateInfoKHR params5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 1, 1, 1, &add5 };
    VkVideoSessionParametersCreateInfoKHR pci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, h265 ? (void *)&params5 : (void *)&params4, 0, VK_NULL_HANDLE, session };
    VkVideoSessionParametersKHR params;
    CHECK(p_vkCreateVideoSessionParametersKHR(c->device, &pci, NULL, &params));

    VkVideoEncodeH264SessionParametersGetInfoKHR get4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_SESSION_PARAMETERS_GET_INFO_KHR, NULL, VK_TRUE, VK_TRUE, 0, 0 };
    VkVideoEncodeH265SessionParametersGetInfoKHR get5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_SESSION_PARAMETERS_GET_INFO_KHR, NULL, VK_TRUE, VK_TRUE, VK_TRUE, 0, 0, 0 };
    VkVideoEncodeSessionParametersGetInfoKHR get = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_SESSION_PARAMETERS_GET_INFO_KHR, h265 ? (void *)&get5 : (void *)&get4, params };
    uint8_t header[1024];
    size_t header_size = 0;
    CHECK(p_vkGetEncodedVideoSessionParametersKHR(c->device, &get, NULL, &header_size, NULL));
    size_t small = header_size - 1;
    EXPECT_EQ(NAME("%s parameter sets, small buffer", codec), p_vkGetEncodedVideoSessionParametersKHR(c->device, &get, NULL, &small, header), VK_INCOMPLETE);
    EXPECT_EQ(NAME("%s parameter sets, bytes written to a small buffer", codec), small, 0);
    if (header_size > sizeof(header)) { printf("FAIL parameter sets of %zu bytes\n", header_size); failures++; return; }
    CHECK(p_vkGetEncodedVideoSessionParametersKHR(c->device, &get, NULL, &header_size, header));
    const uint8_t *sets[8];
    size_t set_sizes[8];
    int set_count = split(header, header_size, sets, set_sizes, 8);
    EXPECT_EQ(NAME("%s parameter sets", codec), set_count, h265 ? 3 : 2);

    /* Pictures, buffers and queries */
    VkImage src[PICTURES], dpb[SLOTS];
    VkImageView src_view[PICTURES], dpb_view[SLOTS];
    for (int i = 0; i < PICTURES; i++) src[i] = make_image(c, &profiles, VK_IMAGE_USAGE_VIDEO_ENCODE_SRC_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &src_view[i]);
    for (int s = 0; s < SLOTS; s++) dpb[s] = make_image(c, &profiles, VK_IMAGE_USAGE_VIDEO_ENCODE_DPB_BIT_KHR, &dpb_view[s]);
    struct vkbuf upload = vkctx_buffer(c, (VkDeviceSize)PICTURES * W * H * 3 / 2, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    for (int i = 0; i < PICTURES; i++) {
        uint8_t *y = (uint8_t *)upload.map + (size_t)i * W * H * 3 / 2, *uv = y + W * H;
        for (int yy = 0; yy < H; yy++)
            for (int x = 0; x < W; x++) y[yy * W + x] = frame_y(i, x, yy);
        for (int yy = 0; yy < H / 2; yy++)
            for (int x = 0; x < W / 2; x++) { uv[yy * W + 2 * x] = frame_cb(i, x, yy); uv[yy * W + 2 * x + 1] = frame_cr(i, x, yy); }
    }
    struct vkbuf bits = vkctx_buffer(c, PICTURES * RANGE, VK_BUFFER_USAGE_VIDEO_ENCODE_DST_BIT_KHR);
    memset(bits.map, 0xCD, PICTURES * RANGE);
    struct vkbuf copied = vkctx_buffer(c, PICTURES * 32, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkQueryPoolVideoEncodeFeedbackCreateInfoKHR feedback = { VK_STRUCTURE_TYPE_QUERY_POOL_VIDEO_ENCODE_FEEDBACK_CREATE_INFO_KHR, &profile,
                                                             VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BUFFER_OFFSET_BIT_KHR | VK_VIDEO_ENCODE_FEEDBACK_BITSTREAM_BYTES_WRITTEN_BIT_KHR };
    VkQueryPoolCreateInfo qpci = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, &feedback, 0, VK_QUERY_TYPE_VIDEO_ENCODE_FEEDBACK_KHR, PICTURES, 0 };
    VkQueryPool pool;
    CHECK(vkCreateQueryPool(c->device, &qpci, NULL, &pool));

    VkCommandBuffer cb = vkctx_begin(c);
    vkCmdResetQueryPool(cb, pool, 0, PICTURES);
    for (int i = 0; i < PICTURES; i++) {
        layout(cb, src[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
        VkDeviceSize base = (VkDeviceSize)i * W * H * 3 / 2;
        VkBufferImageCopy regions[2] = {
            { base, 0, 0, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } },
            { base + W * H, 0, 0, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W / 2, H / 2, 1 } },
        };
        vkCmdCopyBufferToImage(cb, upload.buffer, src[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, regions);
        layout(cb, src[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_VIDEO_ENCODE_SRC_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR);
    }
    for (int s = 0; s < SLOTS; s++)
        layout(cb, dpb[s], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_ENCODE_DPB_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_ENCODE_BIT_KHR);

    VkVideoPictureResourceInfoKHR dpb_pics[SLOTS];
    VkVideoReferenceSlotInfoKHR begin_slots[SLOTS];
    for (int s = 0; s < SLOTS; s++) {
        dpb_pics[s] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, dpb_view[s] };
        begin_slots[s] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, NULL, -1, &dpb_pics[s] };
    }
    VkVideoBeginCodingInfoKHR begin = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, session, params, SLOTS, begin_slots };
    p_vkCmdBeginVideoCodingKHR(cb, &begin);
    VkVideoEncodeRateControlInfoKHR rc = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_RATE_CONTROL_INFO_KHR, NULL, 0, VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR };
    VkVideoCodingControlInfoKHR control = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, &rc,
                                            VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR | VK_VIDEO_CODING_CONTROL_ENCODE_RATE_CONTROL_BIT_KHR };
    p_vkCmdControlVideoCodingKHR(cb, &control);

    for (int i = 0; i < PICTURES; i++) {
        int ref = reference[i], setup = slot_of[i];
        /* The picture that fails never reaches the stream, so the one after it takes its number. */
        uint32_t frame_num = i > FAILING ? i - 1 : i, ref_num = ref < 0 ? 0 : ref;

        StdVideoEncodeH264ReferenceInfo std_ref4 = { { 0 }, STD_VIDEO_H264_PICTURE_TYPE_P, ref_num, 2 * ref, 0, 0, 0 };
        StdVideoEncodeH264ReferenceInfo std_setup4 = { { 0 }, STD_VIDEO_H264_PICTURE_TYPE_P, frame_num, 2 * i, 0, 0, 0 };
        VkVideoEncodeH264DpbSlotInfoKHR slot_ref4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_DPB_SLOT_INFO_KHR, NULL, &std_ref4 };
        VkVideoEncodeH264DpbSlotInfoKHR slot_setup4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_DPB_SLOT_INFO_KHR, NULL, &std_setup4 };
        StdVideoEncodeH265ReferenceInfo std_ref5 = { { 0 }, STD_VIDEO_H265_PICTURE_TYPE_P, ref, 0 };
        StdVideoEncodeH265ReferenceInfo std_setup5 = { { 0 }, STD_VIDEO_H265_PICTURE_TYPE_P, i, 0 };
        VkVideoEncodeH265DpbSlotInfoKHR slot_ref5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_DPB_SLOT_INFO_KHR, NULL, &std_ref5 };
        VkVideoEncodeH265DpbSlotInfoKHR slot_setup5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_DPB_SLOT_INFO_KHR, NULL, &std_setup5 };
        VkVideoReferenceSlotInfoKHR ref_slot = { VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, h265 ? (void *)&slot_ref5 : (void *)&slot_ref4,
                                                 ref < 0 ? 0 : slot_of[ref], &dpb_pics[ref < 0 ? 0 : slot_of[ref]] };
        VkVideoReferenceSlotInfoKHR setup_slot = { VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, h265 ? (void *)&slot_setup5 : (void *)&slot_setup4, setup, &dpb_pics[setup] };

        StdVideoEncodeH264ReferenceListsInfo lists4 = { 0 };
        memset(lists4.RefPicList0, STD_VIDEO_H264_NO_REFERENCE_PICTURE, sizeof(lists4.RefPicList0));
        memset(lists4.RefPicList1, STD_VIDEO_H264_NO_REFERENCE_PICTURE, sizeof(lists4.RefPicList1));
        if (ref >= 0) lists4.RefPicList0[0] = slot_of[ref];
        StdVideoEncodeH264PictureInfo pic4 = { 0 };
        pic4.flags.IdrPicFlag = ref < 0;
        pic4.flags.is_reference = 1;
        pic4.primary_pic_type = ref < 0 ? STD_VIDEO_H264_PICTURE_TYPE_IDR : STD_VIDEO_H264_PICTURE_TYPE_P;
        pic4.frame_num = frame_num;
        pic4.PicOrderCnt = 2 * i;
        pic4.pRefLists = ref < 0 ? NULL : &lists4;
        StdVideoEncodeH264SliceHeader slice4 = { 0 };
        slice4.slice_type = ref < 0 ? STD_VIDEO_H264_SLICE_TYPE_I : STD_VIDEO_H264_SLICE_TYPE_P;
        VkVideoEncodeH264NaluSliceInfoKHR nalu4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_NALU_SLICE_INFO_KHR, NULL, 24 + i, &slice4 };
        VkVideoEncodeH264PictureInfoKHR info4 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H264_PICTURE_INFO_KHR, NULL, 1, &nalu4, &pic4, VK_FALSE };

        StdVideoEncodeH265ReferenceListsInfo lists5 = { 0 };
        memset(lists5.RefPicList0, STD_VIDEO_H265_NO_REFERENCE_PICTURE, sizeof(lists5.RefPicList0));
        memset(lists5.RefPicList1, STD_VIDEO_H265_NO_REFERENCE_PICTURE, sizeof(lists5.RefPicList1));
        if (ref >= 0) lists5.RefPicList0[0] = slot_of[ref];
        StdVideoH265ShortTermRefPicSet rps = { 0 };
        if (ref >= 0) { rps.num_negative_pics = 1; rps.used_by_curr_pic_s0_flag = 1; rps.delta_poc_s0_minus1[0] = i - ref - 1; }
        StdVideoEncodeH265PictureInfo pic5 = { 0 };
        pic5.flags.is_reference = 1;
        pic5.flags.IrapPicFlag = ref < 0;
        pic5.flags.pic_output_flag = 1;
        pic5.pic_type = ref < 0 ? STD_VIDEO_H265_PICTURE_TYPE_IDR : STD_VIDEO_H265_PICTURE_TYPE_P;
        pic5.PicOrderCntVal = i;
        pic5.pRefLists = ref < 0 ? NULL : &lists5;
        pic5.pShortTermRefPicSet = &rps;
        StdVideoEncodeH265SliceSegmentHeader slice5 = { 0 };
        slice5.flags.first_slice_segment_in_pic_flag = 1;
        slice5.slice_type = ref < 0 ? STD_VIDEO_H265_SLICE_TYPE_I : STD_VIDEO_H265_SLICE_TYPE_P;
        slice5.MaxNumMergeCand = 5;
        VkVideoEncodeH265NaluSliceSegmentInfoKHR nalu5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_NALU_SLICE_SEGMENT_INFO_KHR, NULL, 24 + i, &slice5 };
        VkVideoEncodeH265PictureInfoKHR info5 = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_H265_PICTURE_INFO_KHR, NULL, 1, &nalu5, &pic5 };

        VkVideoInlineQueryInfoKHR inline_query = { VK_STRUCTURE_TYPE_VIDEO_INLINE_QUERY_INFO_KHR, &info5, pool, i, 1 };
        VkVideoEncodeInfoKHR ei = { VK_STRUCTURE_TYPE_VIDEO_ENCODE_INFO_KHR, h265 ? (void *)&inline_query : (void *)&info4, 0, bits.buffer,
                                    (VkDeviceSize)i * RANGE, i == FAILING ? 16 : RANGE,
                                    { VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, src_view[i] },
                                    &setup_slot, ref < 0 ? 0 : 1, ref < 0 ? NULL : &ref_slot, 0 };
        if (!h265) vkCmdBeginQuery(cb, pool, i, 0);
        p_vkCmdEncodeVideoKHR(cb, &ei);
        if (!h265) vkCmdEndQuery(cb, pool, i);
    }
    VkVideoEndCodingInfoKHR end = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    p_vkCmdEndVideoCodingKHR(cb, &end);
    vkCmdCopyQueryPoolResults(cb, pool, 0, PICTURES, copied.buffer, 0, 32, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT | VK_QUERY_RESULT_WITH_STATUS_BIT_KHR);
    vkctx_submit(c, cb);

    int32_t results[PICTURES][3];
    CHECK(vkGetQueryPoolResults(c->device, pool, 0, PICTURES, sizeof(results), results, 12, VK_QUERY_RESULT_WITH_STATUS_BIT_KHR));
    for (int i = 0; i < PICTURES; i++) {
        VkQueryResultStatusKHR want = i == FAILING ? VK_QUERY_RESULT_STATUS_INSUFFICIENT_BITSTREAM_BUFFER_RANGE_KHR : VK_QUERY_RESULT_STATUS_COMPLETE_KHR;
        EXPECT_EQ(NAME("%s picture %d: status", codec, i), (uint32_t)results[i][2], (uint32_t)want);
        EXPECT_EQ(NAME("%s picture %d: has bytes", codec, i), results[i][1] > 0, i != FAILING);
        const int64_t *copy = (const int64_t *)((const uint8_t *)copied.map + 32 * i);
        EXPECT_EQ(NAME("%s picture %d: copied offset", codec, i), copy[0], results[i][0]);
        EXPECT_EQ(NAME("%s picture %d: copied size", codec, i), copy[1], results[i][1]);
        EXPECT_EQ(NAME("%s picture %d: copied status", codec, i), copy[2], (int64_t)results[i][2]);
        const uint8_t *b = (const uint8_t *)bits.map + (size_t)i * RANGE + results[i][0] + results[i][1];
        EXPECT_EQ(NAME("%s picture %d: bytes past the end", codec, i), *b, 0xCD);
    }

    /* Decode */
    CMFormatDescriptionRef fd = NULL;
    OSStatus status = h265 ? CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, set_count, sets, set_sizes, 4, NULL, &fd)
                           : CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, set_count, sets, set_sizes, 4, &fd);
    EXPECT_EQ(NAME("%s parameter sets are valid", codec), status, 0);
    struct decoded d = { 0 };
    VTDecompressionOutputCallbackRecord callback = { decoded_frame, &d };
    int pf = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef pfn = CFNumberCreate(NULL, kCFNumberIntType, &pf);
    CFDictionaryRef attributes = CFDictionaryCreate(NULL, (const void *[]){ kCVPixelBufferPixelFormatTypeKey }, (const void *[]){ pfn }, 1,
                                                    &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    VTDecompressionSessionRef vt = NULL;
    if (fd) status = VTDecompressionSessionCreate(NULL, fd, NULL, attributes, &callback, &vt);
    EXPECT_EQ(NAME("%s decoder", codec), status, 0);
    for (int i = 0; vt && i < PICTURES; i++) {
        if (i == FAILING || results[i][1] <= 0) continue;
        const uint8_t *nal[8];
        size_t size[8];
        int nals = split((const uint8_t *)bits.map + (size_t)i * RANGE + results[i][0], results[i][1], nal, size, 8);
        uint8_t *avcc = malloc(results[i][1] + 64);
        size_t n = 0;
        for (int k = 0; k < nals; k++) {
            int type = h265 ? (nal[k][0] >> 1) & 63 : nal[k][0] & 31;
            if (h265 && type >= 32) {
                /* A key frame can bring the parameter sets along: they are the ones to write. */
                int same = 0;
                for (int s = 0; s < set_count; s++) same |= set_sizes[s] == size[k] && !memcmp(sets[s], nal[k], size[k]);
                EXPECT_EQ(NAME("%s picture %d: parameter set %d is the encoded one", codec, i, type), same, 1);
                continue;
            }
            EXPECT_EQ(NAME("%s picture %d: is a key frame", codec, i), h265 ? (type >= 16 && type < 24) : type == 5, i == 0);
            avcc[n] = size[k] >> 24; avcc[n + 1] = size[k] >> 16; avcc[n + 2] = size[k] >> 8; avcc[n + 3] = size[k];
            memcpy(avcc + n + 4, nal[k], size[k]);
            n += 4 + size[k];
        }
        CMBlockBufferRef block;
        CMSampleBufferRef sample;
        CMBlockBufferCreateWithMemoryBlock(NULL, avcc, n, kCFAllocatorNull, NULL, 0, n, 0, &block);
        CMSampleBufferCreateReady(NULL, block, fd, 1, 0, NULL, 1, &n, &sample);
        int before = d.count;
        d.t = i;
        VTDecompressionSessionDecodeFrame(vt, sample, 0, NULL, NULL);
        VTDecompressionSessionWaitForAsynchronousFrames(vt);
        EXPECT_EQ(NAME("%s picture %d: decoded", codec, i), d.count, before + 1);
        int ok = d.count == before + 1 && d.luma < 4 && d.chroma < 4;
        if (!ok) printf("%s picture %d: %d bytes, mean luma error %.2f, chroma %.2f\n", codec, i, results[i][1], d.luma, d.chroma);
        EXPECT_EQ(NAME("%s picture %d: close to its source", codec, i), ok, 1);
        CFRelease(sample);
        CFRelease(block);
        free(avcc);
    }
    if (vt) { VTDecompressionSessionInvalidate(vt); CFRelease(vt); }
    if (fd) CFRelease(fd);
    CFRelease(attributes);
    CFRelease(pfn);
    vkDestroyQueryPool(c->device, pool, NULL);
    p_vkDestroyVideoSessionParametersKHR(c->device, params, NULL);
    p_vkDestroyVideoSessionKHR(c->device, session, NULL);
}

int main(void)
{
    struct vkctx c;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_video_queue", "VK_KHR_video_encode_queue", "VK_KHR_video_encode_h264",
                                      "VK_KHR_video_encode_h265", "VK_KHR_video_maintenance1" };
    VkPhysicalDeviceVideoMaintenance1FeaturesKHR vm1 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_MAINTENANCE_1_FEATURES_KHR, NULL, VK_TRUE };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, &vm1 };
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    vkctx_init(&c, &f2, de, 6);
    test_codec(&c, 0);
    test_codec(&c, 1);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
