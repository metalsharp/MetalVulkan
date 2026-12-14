/* GPU test: Vulkan Video H.264 decoding (VK_KHR_video_queue, VK_KHR_video_decode_queue, VK_KHR_video_decode_h264).
 * VideoToolbox's encoder makes a High profile stream with B frames from moving test frames; the test parses its
 * parameter sets and slice headers into the Std structs, decodes every picture in decode order into an output image of its
 * own (with separate DPB images: MoltenVK's multi-planar images have one layer), and compares each with its frame. Also checks the queue
 * family, capability and format queries. */
// LDFLAGS: -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation
#include "vkcommon.h"
#include <math.h>
#include <VideoToolbox/VideoToolbox.h>

#define W 256
#define H 128
#define FRAMES 12
#define DPB_SLOTS 8

/* ---- Test frames (NV12, video range) ---- */

static uint8_t frame_y(int t, int x, int y)
{
    double v = 120 + 50 * sin((x + 4 * t) / 13.0) + 30 * cos((y - 3 * t) / 9.0);
    if (x >= 40 + 6 * t && x < 90 + 6 * t && y >= 30 && y < 80) v = 220;   /* a moving box */
    return (uint8_t)fmax(16, fmin(235, v));
}
static uint8_t frame_cb(int t, int x, int y) { return (uint8_t)(128 + 40 * sin((x + y + 5 * t) / 17.0)); }
static uint8_t frame_cr(int t, int x, int y) { return (uint8_t)(128 + 40 * cos((x - y + 3 * t) / 11.0)); }

/* ---- Encoding with VideoToolbox ---- */

struct encoded {
    uint8_t *avcc[FRAMES * 2];
    size_t size[FRAMES * 2];
    int source[FRAMES * 2];
    int count;
    CMFormatDescriptionRef format;
};

static void encoded_frame(void *refcon, void *source, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample)
{
    struct encoded *e = refcon;
    if (status != noErr || !sample) return;
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    size_t n = CMBlockBufferGetDataLength(block);
    e->avcc[e->count] = malloc(n);
    CMBlockBufferCopyDataBytes(block, 0, n, e->avcc[e->count]);
    e->size[e->count] = n;
    e->source[e->count] = (int)(intptr_t)source;
    if (!e->format) { e->format = CMSampleBufferGetFormatDescription(sample); CFRetain(e->format); }
    e->count++;
}

static void set_number(VTCompressionSessionRef s, CFStringRef key, int value)
{
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &value);
    VTSessionSetProperty(s, key, n);
    CFRelease(n);
}

static int encode(struct encoded *e)
{
    VTCompressionSessionRef s;
    if (VTCompressionSessionCreate(NULL, W, H, kCMVideoCodecType_H264, NULL, NULL, NULL, encoded_frame, e, &s) != noErr) return 0;
    VTSessionSetProperty(s, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_High_AutoLevel);
    VTSessionSetProperty(s, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanTrue);
    VTSessionSetProperty(s, kVTCompressionPropertyKey_RealTime, kCFBooleanFalse);
    set_number(s, kVTCompressionPropertyKey_AverageBitRate, 6000000);
    set_number(s, kVTCompressionPropertyKey_MaxKeyFrameInterval, 100);
    VTCompressionSessionPrepareToEncodeFrames(s);
    for (int t = 0; t < FRAMES; t++) {
        CVPixelBufferRef pb;
        CVPixelBufferCreate(NULL, W, H, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, NULL, &pb);
        CVPixelBufferLockBaseAddress(pb, 0);
        uint8_t *py = CVPixelBufferGetBaseAddressOfPlane(pb, 0), *pc = CVPixelBufferGetBaseAddressOfPlane(pb, 1);
        size_t sy = CVPixelBufferGetBytesPerRowOfPlane(pb, 0), sc = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) py[y * sy + x] = frame_y(t, x, y);
        for (int y = 0; y < H / 2; y++)
            for (int x = 0; x < W / 2; x++) { pc[y * sc + 2 * x] = frame_cb(t, x, y); pc[y * sc + 2 * x + 1] = frame_cr(t, x, y); }
        CVPixelBufferUnlockBaseAddress(pb, 0);
        VTCompressionSessionEncodeFrame(s, pb, CMTimeMake(t, 30), kCMTimeInvalid, NULL, (void *)(intptr_t)t, NULL);
        CVPixelBufferRelease(pb);
    }
    VTCompressionSessionCompleteFrames(s, kCMTimeInvalid);
    VTCompressionSessionInvalidate(s);
    CFRelease(s);
    return e->count == FRAMES && e->format;
}

/* ---- Bitstream parsing ---- */

struct bits { uint8_t d[4096]; size_t n, pos; };

static void rbsp(struct bits *b, const uint8_t *nal, size_t n)
{
    b->n = b->pos = 0;
    int zeros = 0;
    for (size_t i = 1; i < n && b->n < sizeof(b->d); i++) {   /* skips the NAL header */
        if (zeros >= 2 && nal[i] == 3) { zeros = 0; continue; }
        b->d[b->n++] = nal[i];
        zeros = nal[i] ? 0 : zeros + 1;
    }
}
static uint32_t u(struct bits *b, int count)
{
    uint32_t v = 0;
    for (int i = 0; i < count; i++, b->pos++) v = (v << 1) | ((b->pos >> 3) < b->n ? (b->d[b->pos >> 3] >> (7 - (b->pos & 7))) & 1 : 0);
    return v;
}
static uint32_t ue(struct bits *b)
{
    int lz = 0;
    while (!u(b, 1) && lz < 32) lz++;
    return (lz ? ((1u << lz) - 1 + u(b, lz)) : 0);
}
static int32_t se(struct bits *b) { uint32_t k = ue(b); return (k & 1) ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2); }
static int more_rbsp_data(struct bits *b)
{
    size_t last = b->n * 8;
    while (last > 0 && !((b->d[(last - 1) >> 3] >> (7 - ((last - 1) & 7))) & 1)) last--;
    return b->pos + 1 < last;
}

static void scaling_list(struct bits *b, uint8_t *list, int size, uint16_t *use_default, int index)
{
    int last = 8, next = 8;
    for (int j = 0; j < size; j++) {
        if (next) {
            next = (last + se(b) + 256) % 256;
            if (j == 0 && next == 0) { *use_default |= 1 << index; return; }
        }
        list[j] = (uint8_t)(next ? next : last);
        last = list[j];
    }
}
static void scaling_lists(struct bits *b, StdVideoH264ScalingLists *l, int count)
{
    for (int i = 0; i < count; i++) {
        if (!u(b, 1)) continue;
        l->scaling_list_present_mask |= 1 << i;
        if (i < 6) scaling_list(b, l->ScalingList4x4[i], 16, &l->use_default_scaling_matrix_mask, i);
        else scaling_list(b, l->ScalingList8x8[i - 6], 64, &l->use_default_scaling_matrix_mask, i);
    }
}

static void hrd(struct bits *b, StdVideoH264HrdParameters *h)
{
    h->cpb_cnt_minus1 = ue(b);
    h->bit_rate_scale = u(b, 4);
    h->cpb_size_scale = u(b, 4);
    for (int i = 0; i <= h->cpb_cnt_minus1 && i < 32; i++) {
        h->bit_rate_value_minus1[i] = ue(b);
        h->cpb_size_value_minus1[i] = ue(b);
        h->cbr_flag[i] = u(b, 1);
    }
    h->initial_cpb_removal_delay_length_minus1 = u(b, 5);
    h->cpb_removal_delay_length_minus1 = u(b, 5);
    h->dpb_output_delay_length_minus1 = u(b, 5);
    h->time_offset_length = u(b, 5);
}

static StdVideoH264SequenceParameterSet sps;
static StdVideoH264SequenceParameterSetVui vui;
static StdVideoH264HrdParameters sps_hrd;
static StdVideoH264ScalingLists sps_lists, pps_lists;
static int32_t poc_cycle[256];
static StdVideoH264PictureParameterSet pps;

static void parse_sps(const uint8_t *nal, size_t n)
{
    static const uint8_t levels[] = { 10, 11, 12, 13, 20, 21, 22, 30, 31, 32, 40, 41, 42, 50, 51, 52, 60, 61, 62 };
    struct bits b;
    rbsp(&b, nal, n);
    sps.profile_idc = (StdVideoH264ProfileIdc)u(&b, 8);
    sps.flags.constraint_set0_flag = u(&b, 1);
    sps.flags.constraint_set1_flag = u(&b, 1);
    sps.flags.constraint_set2_flag = u(&b, 1);
    sps.flags.constraint_set3_flag = u(&b, 1);
    sps.flags.constraint_set4_flag = u(&b, 1);
    sps.flags.constraint_set5_flag = u(&b, 1);
    u(&b, 2);
    uint32_t level = u(&b, 8);
    sps.level_idc = STD_VIDEO_H264_LEVEL_IDC_5_2;
    for (uint32_t i = 0; i < sizeof(levels); i++) if (levels[i] == level) sps.level_idc = (StdVideoH264LevelIdc)i;
    sps.seq_parameter_set_id = ue(&b);
    sps.chroma_format_idc = STD_VIDEO_H264_CHROMA_FORMAT_IDC_420;
    int p = sps.profile_idc;
    if (p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 || p == 86 || p == 118 || p == 128) {
        sps.chroma_format_idc = (StdVideoH264ChromaFormatIdc)ue(&b);
        if (sps.chroma_format_idc == 3) sps.flags.separate_colour_plane_flag = u(&b, 1);
        sps.bit_depth_luma_minus8 = ue(&b);
        sps.bit_depth_chroma_minus8 = ue(&b);
        sps.flags.qpprime_y_zero_transform_bypass_flag = u(&b, 1);
        sps.flags.seq_scaling_matrix_present_flag = u(&b, 1);
        if (sps.flags.seq_scaling_matrix_present_flag) { scaling_lists(&b, &sps_lists, sps.chroma_format_idc != 3 ? 8 : 12); sps.pScalingLists = &sps_lists; }
    }
    sps.log2_max_frame_num_minus4 = ue(&b);
    sps.pic_order_cnt_type = (StdVideoH264PocType)ue(&b);
    if (sps.pic_order_cnt_type == 0) {
        sps.log2_max_pic_order_cnt_lsb_minus4 = ue(&b);
    } else if (sps.pic_order_cnt_type == 1) {
        sps.flags.delta_pic_order_always_zero_flag = u(&b, 1);
        sps.offset_for_non_ref_pic = se(&b);
        sps.offset_for_top_to_bottom_field = se(&b);
        sps.num_ref_frames_in_pic_order_cnt_cycle = ue(&b);
        for (int i = 0; i < sps.num_ref_frames_in_pic_order_cnt_cycle; i++) poc_cycle[i] = se(&b);
        sps.pOffsetForRefFrame = poc_cycle;
    }
    sps.max_num_ref_frames = ue(&b);
    sps.flags.gaps_in_frame_num_value_allowed_flag = u(&b, 1);
    sps.pic_width_in_mbs_minus1 = ue(&b);
    sps.pic_height_in_map_units_minus1 = ue(&b);
    sps.flags.frame_mbs_only_flag = u(&b, 1);
    if (!sps.flags.frame_mbs_only_flag) sps.flags.mb_adaptive_frame_field_flag = u(&b, 1);
    sps.flags.direct_8x8_inference_flag = u(&b, 1);
    sps.flags.frame_cropping_flag = u(&b, 1);
    if (sps.flags.frame_cropping_flag) {
        sps.frame_crop_left_offset = ue(&b);
        sps.frame_crop_right_offset = ue(&b);
        sps.frame_crop_top_offset = ue(&b);
        sps.frame_crop_bottom_offset = ue(&b);
    }
    sps.flags.vui_parameters_present_flag = u(&b, 1);
    if (sps.flags.vui_parameters_present_flag) {
        sps.pSequenceParameterSetVui = &vui;
        vui.flags.aspect_ratio_info_present_flag = u(&b, 1);
        if (vui.flags.aspect_ratio_info_present_flag) {
            vui.aspect_ratio_idc = (StdVideoH264AspectRatioIdc)u(&b, 8);
            if (vui.aspect_ratio_idc == 255) { vui.sar_width = u(&b, 16); vui.sar_height = u(&b, 16); }
        }
        vui.flags.overscan_info_present_flag = u(&b, 1);
        if (vui.flags.overscan_info_present_flag) vui.flags.overscan_appropriate_flag = u(&b, 1);
        vui.flags.video_signal_type_present_flag = u(&b, 1);
        if (vui.flags.video_signal_type_present_flag) {
            vui.video_format = u(&b, 3);
            vui.flags.video_full_range_flag = u(&b, 1);
            vui.flags.color_description_present_flag = u(&b, 1);
            if (vui.flags.color_description_present_flag) {
                vui.colour_primaries = u(&b, 8);
                vui.transfer_characteristics = u(&b, 8);
                vui.matrix_coefficients = u(&b, 8);
            }
        }
        vui.flags.chroma_loc_info_present_flag = u(&b, 1);
        if (vui.flags.chroma_loc_info_present_flag) {
            vui.chroma_sample_loc_type_top_field = ue(&b);
            vui.chroma_sample_loc_type_bottom_field = ue(&b);
        }
        vui.flags.timing_info_present_flag = u(&b, 1);
        if (vui.flags.timing_info_present_flag) {
            vui.num_units_in_tick = u(&b, 32);
            vui.time_scale = u(&b, 32);
            vui.flags.fixed_frame_rate_flag = u(&b, 1);
        }
        vui.flags.nal_hrd_parameters_present_flag = u(&b, 1);
        if (vui.flags.nal_hrd_parameters_present_flag) hrd(&b, &sps_hrd);
        vui.flags.vcl_hrd_parameters_present_flag = u(&b, 1);
        if (vui.flags.vcl_hrd_parameters_present_flag) hrd(&b, &sps_hrd);
        if (vui.flags.nal_hrd_parameters_present_flag || vui.flags.vcl_hrd_parameters_present_flag) { vui.pHrdParameters = &sps_hrd; u(&b, 1); }
        u(&b, 1);   /* pic_struct_present_flag */
        vui.flags.bitstream_restriction_flag = u(&b, 1);
        if (vui.flags.bitstream_restriction_flag) {
            u(&b, 1);
            ue(&b);
            ue(&b);
            ue(&b);
            ue(&b);
            vui.max_num_reorder_frames = ue(&b);
            vui.max_dec_frame_buffering = ue(&b);
        }
    }
}

static void parse_pps(const uint8_t *nal, size_t n)
{
    struct bits b;
    rbsp(&b, nal, n);
    pps.pic_parameter_set_id = ue(&b);
    pps.seq_parameter_set_id = ue(&b);
    pps.flags.entropy_coding_mode_flag = u(&b, 1);
    pps.flags.bottom_field_pic_order_in_frame_present_flag = u(&b, 1);
    ue(&b);   /* num_slice_groups_minus1: 0 */
    pps.num_ref_idx_l0_default_active_minus1 = ue(&b);
    pps.num_ref_idx_l1_default_active_minus1 = ue(&b);
    pps.flags.weighted_pred_flag = u(&b, 1);
    pps.weighted_bipred_idc = (StdVideoH264WeightedBipredIdc)u(&b, 2);
    pps.pic_init_qp_minus26 = se(&b);
    pps.pic_init_qs_minus26 = se(&b);
    pps.chroma_qp_index_offset = se(&b);
    pps.flags.deblocking_filter_control_present_flag = u(&b, 1);
    pps.flags.constrained_intra_pred_flag = u(&b, 1);
    pps.flags.redundant_pic_cnt_present_flag = u(&b, 1);
    pps.second_chroma_qp_index_offset = pps.chroma_qp_index_offset;
    if (more_rbsp_data(&b)) {
        pps.flags.transform_8x8_mode_flag = u(&b, 1);
        pps.flags.pic_scaling_matrix_present_flag = u(&b, 1);
        if (pps.flags.pic_scaling_matrix_present_flag) {
            scaling_lists(&b, &pps_lists, 6 + (pps.flags.transform_8x8_mode_flag ? 2 : 0));
            pps.pScalingLists = &pps_lists;
        }
        pps.second_chroma_qp_index_offset = se(&b);
    }
}

/* ---- Vulkan ---- */

static VkImage make_image(struct vkctx *c, const void *profiles, uint32_t layers, VkImageUsageFlags usage, VkImageView *view)
{
    VkImageCreateInfo ici = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, profiles, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
                              { W, H, 1 }, 1, layers, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, usage, VK_SHARING_MODE_EXCLUSIVE,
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
    VkImageViewCreateInfo vci = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &vu, 0, image, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM,
                                  { 0 }, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers } };
    CHECK(vkCreateImageView(c->device, &vci, NULL, view));
    return image;
}

static void layout(VkCommandBuffer cb, VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src, VkPipelineStageFlags2 dst)
{
    VkImageMemoryBarrier2 b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, NULL, src, VK_ACCESS_2_MEMORY_WRITE_BIT, dst,
                                VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT, from, to, VK_QUEUE_FAMILY_IGNORED,
                                VK_QUEUE_FAMILY_IGNORED, image, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS } };
    VkDependencyInfo di = { VK_STRUCTURE_TYPE_DEPENDENCY_INFO, NULL, 0, 0, NULL, 0, NULL, 1, &b };
    vkCmdPipelineBarrier2(cb, &di);
}

int main(void)
{
    struct encoded e = { 0 };
    if (!encode(&e)) {
        printf("FAIL: VideoToolbox could not encode the test stream\n");
        return 1;
    }
    const uint8_t *ps;
    size_t ps_size, ps_count;
    int header_len;
    CMVideoFormatDescriptionGetH264ParameterSetAtIndex(e.format, 0, &ps, &ps_size, &ps_count, &header_len);
    parse_sps(ps, ps_size);
    CMVideoFormatDescriptionGetH264ParameterSetAtIndex(e.format, 1, &ps, &ps_size, NULL, NULL);
    parse_pps(ps, ps_size);
    printf("stream: profile %d, %d frames, poc type %d, decode order:", sps.profile_idc, e.count, sps.pic_order_cnt_type);
    for (int i = 0; i < e.count; i++) printf(" %d", e.source[i]);
    printf("\n");

    struct vkctx c;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_video_queue", "VK_KHR_video_decode_queue", "VK_KHR_video_decode_h264" };
    VkPhysicalDeviceVulkan13Features v13 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    v13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v13 };
    vkctx_init(&c, &f2, de, 4);
    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR getCaps = (PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR)vkGetInstanceProcAddr(c.instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR");
    PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR getFormats = (PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR)vkGetInstanceProcAddr(c.instance, "vkGetPhysicalDeviceVideoFormatPropertiesKHR");
#define DEV(fn) PFN_##fn p_##fn = (PFN_##fn)vkGetDeviceProcAddr(c.device, #fn); if (!p_##fn) { printf("FAIL: missing " #fn "\n"); return 1; }
    DEV(vkCreateVideoSessionKHR) DEV(vkGetVideoSessionMemoryRequirementsKHR) DEV(vkCreateVideoSessionParametersKHR)
    DEV(vkCmdBeginVideoCodingKHR) DEV(vkCmdEndVideoCodingKHR) DEV(vkCmdControlVideoCodingKHR) DEV(vkCmdDecodeVideoKHR)
    DEV(vkDestroyVideoSessionKHR) DEV(vkDestroyVideoSessionParametersKHR)
    if (!getCaps || !getFormats) { printf("FAIL: missing physical device video queries\n"); return 1; }

    /* Queue family 0 decodes H.264. */
    VkQueueFamilyVideoPropertiesKHR qvideo = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_VIDEO_PROPERTIES_KHR };
    VkQueueFamilyProperties2 qprops = { VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2, &qvideo };
    uint32_t qcount = 1;
    vkGetPhysicalDeviceQueueFamilyProperties2(c.physical, &qcount, &qprops);
    EXPECT_EQ("queue family 0 video decode", !!(qprops.queueFamilyProperties.queueFlags & VK_QUEUE_VIDEO_DECODE_BIT_KHR), 1);
    EXPECT_EQ("queue family 0 decodes H.264", !!(qvideo.videoCodecOperations & VK_VIDEO_CODEC_OPERATION_DECODE_H264_BIT_KHR), 1);

    VkVideoDecodeH264ProfileInfoKHR h264_profile = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PROFILE_INFO_KHR, NULL, sps.profile_idc,
                                                     VK_VIDEO_DECODE_H264_PICTURE_LAYOUT_PROGRESSIVE_KHR };
    VkVideoProfileInfoKHR profile = { VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, &h264_profile, VK_VIDEO_CODEC_OPERATION_DECODE_H264_BIT_KHR,
                                      VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR, VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR };
    VkVideoProfileListInfoKHR profiles = { VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, NULL, 1, &profile };

    VkVideoDecodeH264CapabilitiesKHR h264_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_CAPABILITIES_KHR };
    VkVideoDecodeCapabilitiesKHR decode_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, &h264_caps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &decode_caps };
    EXPECT_EQ("video capabilities", getCaps(c.physical, &profile, &caps), VK_SUCCESS);
    EXPECT_EQ("distinct output", !!(decode_caps.flags & VK_VIDEO_DECODE_CAPABILITY_DPB_AND_OUTPUT_DISTINCT_BIT_KHR), 1);
    VkVideoDecodeH264ProfileInfoKHR interlaced = h264_profile;
    interlaced.pictureLayout = VK_VIDEO_DECODE_H264_PICTURE_LAYOUT_INTERLACED_INTERLEAVED_LINES_BIT_KHR;
    VkVideoProfileInfoKHR interlaced_profile = profile;
    interlaced_profile.pNext = &interlaced;
    EXPECT_EQ("interlaced unsupported", getCaps(c.physical, &interlaced_profile, &caps), VK_ERROR_VIDEO_PICTURE_LAYOUT_NOT_SUPPORTED_KHR);

    VkPhysicalDeviceVideoFormatInfoKHR format_info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR, &profiles,
                                                       VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
    uint32_t format_count = 0;
    EXPECT_EQ("format count", getFormats(c.physical, &format_info, &format_count, NULL), VK_SUCCESS);
    VkVideoFormatPropertiesKHR format = { VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR };
    format_count = 1;
    getFormats(c.physical, &format_info, &format_count, &format);
    EXPECT_EQ("output format", format.format, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM);

    /* Each output picture in an image of its own; references in separate DPB images. */
    VkImageView out_view[FRAMES], dpb_view[DPB_SLOTS];
    VkImage out_image[FRAMES], dpb_image[DPB_SLOTS];
    for (int i = 0; i < FRAMES; i++)
        out_image[i] = make_image(&c, &profiles, 1, VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &out_view[i]);
    for (int s = 0; s < DPB_SLOTS; s++) dpb_image[s] = make_image(&c, &profiles, 1, VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR, &dpb_view[s]);

    /* The bitstream: each picture's NAL units with start codes. */
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &profiles, 0, 0, VK_BUFFER_USAGE_VIDEO_DECODE_SRC_BIT_KHR,
                               VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
    size_t total = 0;
    for (int i = 0; i < e.count; i++) total += ((e.size[i] + 64) + 255) & ~(size_t)255;
    bci.size = total;
    struct vkbuf bits = { 0 };
    CHECK(vkCreateBuffer(c.device, &bci, NULL, &bits.buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c.device, bits.buffer, &req);
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size,
                                 vkctx_memory_type(&c, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) };
    CHECK(vkAllocateMemory(c.device, &mai, NULL, &bits.memory));
    CHECK(vkBindBufferMemory(c.device, bits.buffer, bits.memory, 0));
    CHECK(vkMapMemory(c.device, bits.memory, 0, VK_WHOLE_SIZE, 0, &bits.map));

    VkDeviceSize offsets[FRAMES * 2], sizes[FRAMES * 2];
    uint32_t slice_offsets[FRAMES * 2][8], slice_counts[FRAMES * 2];
    StdVideoDecodeH264PictureInfo pictures[FRAMES * 2];
    memset(pictures, 0, sizeof(pictures));
    size_t at = 0;
    int32_t prev_msb = 0, prev_lsb = 0;
    for (int i = 0; i < e.count; i++) {
        uint8_t *dst = (uint8_t *)bits.map + at;
        size_t n = 0;
        slice_counts[i] = 0;
        for (size_t p = 0; p + 4 <= e.size[i];) {
            uint32_t len = (uint32_t)e.avcc[i][p] << 24 | e.avcc[i][p + 1] << 16 | e.avcc[i][p + 2] << 8 | e.avcc[i][p + 3];
            const uint8_t *nal = e.avcc[i] + p + 4;
            int type = nal[0] & 0x1F;
            if ((type == 1 || type == 5) && slice_counts[i] < 8) {
                slice_offsets[i][slice_counts[i]++] = (uint32_t)n;
                if (slice_counts[i] == 1) {
                    /* The first slice header, for the picture's Std info. */
                    struct bits b;
                    rbsp(&b, nal, len);
                    ue(&b);
                    uint32_t slice_type = ue(&b);
                    StdVideoDecodeH264PictureInfo *pic = &pictures[i];
                    pic->pic_parameter_set_id = ue(&b);
                    pic->seq_parameter_set_id = sps.seq_parameter_set_id;
                    pic->frame_num = u(&b, sps.log2_max_frame_num_minus4 + 4);
                    pic->flags.IdrPicFlag = type == 5;
                    pic->flags.is_intra = slice_type % 5 == 2;
                    pic->flags.is_reference = (nal[0] >> 5) != 0;
                    if (type == 5) pic->idr_pic_id = ue(&b);
                    if (sps.pic_order_cnt_type == 0) {
                        int32_t max = 1 << (sps.log2_max_pic_order_cnt_lsb_minus4 + 4);
                        int32_t lsb = u(&b, sps.log2_max_pic_order_cnt_lsb_minus4 + 4);
                        if (type == 5) prev_msb = prev_lsb = 0;
                        int32_t msb = prev_msb;
                        if (lsb < prev_lsb && prev_lsb - lsb >= max / 2) msb += max;
                        else if (lsb > prev_lsb && lsb - prev_lsb > max / 2) msb -= max;
                        pic->PicOrderCnt[0] = pic->PicOrderCnt[1] = msb + lsb;
                        if (pic->flags.is_reference) { prev_msb = msb; prev_lsb = lsb; }
                    } else {
                        pic->PicOrderCnt[0] = pic->PicOrderCnt[1] = 2 * pic->frame_num;
                    }
                }
            }
            static const uint8_t start[4] = { 0, 0, 0, 1 };
            memcpy(dst + n, start, 4);
            memcpy(dst + n + 4, nal, len);
            n += 4 + len;
            p += 4 + len;
        }
        offsets[i] = at;
        sizes[i] = (n + 255) & ~(VkDeviceSize)255;
        at += ((e.size[i] + 64) + 255) & ~(size_t)255;
    }

    VkExtensionProperties std_version = { VK_STD_VULKAN_VIDEO_CODEC_H264_DECODE_EXTENSION_NAME, VK_STD_VULKAN_VIDEO_CODEC_H264_DECODE_SPEC_VERSION };
    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, c.queue_family, 0, &profile,
                                        VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, { W, H }, VK_FORMAT_G8_B8R8_2PLANE_420_UNORM, DPB_SLOTS,
                                        DPB_SLOTS - 1, &std_version };
    VkVideoSessionKHR session;
    CHECK(p_vkCreateVideoSessionKHR(c.device, &sci, NULL, &session));
    uint32_t mem_count = 99;
    p_vkGetVideoSessionMemoryRequirementsKHR(c.device, session, &mem_count, NULL);
    EXPECT_EQ("session memory requirements", mem_count, 0);

    VkVideoDecodeH264SessionParametersAddInfoKHR add = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_SESSION_PARAMETERS_ADD_INFO_KHR, NULL, 1, &sps, 1, &pps };
    VkVideoDecodeH264SessionParametersCreateInfoKHR h264_params = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 1, 1, &add };
    VkVideoSessionParametersCreateInfoKHR pci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, &h264_params, 0, VK_NULL_HANDLE, session };
    VkVideoSessionParametersKHR params;
    CHECK(p_vkCreateVideoSessionParametersKHR(c.device, &pci, NULL, &params));

    struct vkbuf readback = vkctx_buffer(&c, (VkDeviceSize)FRAMES * W * H * 3 / 2, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandBuffer cb = vkctx_begin(&c);
    for (int i = 0; i < FRAMES; i++)
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);
    for (int s = 0; s < DPB_SLOTS; s++)
        layout(cb, dpb_image[s], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);

    VkVideoPictureResourceInfoKHR dpb_pics[DPB_SLOTS];
    StdVideoDecodeH264ReferenceInfo ref_std[DPB_SLOTS];
    VkVideoDecodeH264DpbSlotInfoKHR ref_h264[DPB_SLOTS];
    VkVideoReferenceSlotInfoKHR slots[DPB_SLOTS];
    int slot_used[DPB_SLOTS] = { 0 };
    for (int s = 0; s < DPB_SLOTS; s++) {
        dpb_pics[s] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, dpb_view[s] };
        memset(&ref_std[s], 0, sizeof(ref_std[s]));
        ref_h264[s] = (VkVideoDecodeH264DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_DPB_SLOT_INFO_KHR, NULL, &ref_std[s] };
        slots[s] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &ref_h264[s], -1, &dpb_pics[s] };
    }
    VkVideoBeginCodingInfoKHR begin = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, session, params, DPB_SLOTS, slots };
    p_vkCmdBeginVideoCodingKHR(cb, &begin);
    VkVideoCodingControlInfoKHR reset = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, NULL, VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR };
    p_vkCmdControlVideoCodingKHR(cb, &reset);
    int next_slot = 0;
    for (int i = 0; i < e.count; i++) {
        /* References: the slots holding reference pictures. Setup: the next slot round robin. */
        VkVideoReferenceSlotInfoKHR refs[DPB_SLOTS];
        uint32_t ref_count = 0;
        int setup = next_slot;
        for (int s = 0; s < DPB_SLOTS; s++) {
            if (!slot_used[s] || s == setup) continue;
            refs[ref_count] = slots[s];
            refs[ref_count].slotIndex = s;
            ref_count++;
        }
        StdVideoDecodeH264ReferenceInfo setup_std = { 0 };
        setup_std.FrameNum = pictures[i].frame_num;
        setup_std.PicOrderCnt[0] = setup_std.PicOrderCnt[1] = pictures[i].PicOrderCnt[0];
        VkVideoDecodeH264DpbSlotInfoKHR setup_h264 = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_DPB_SLOT_INFO_KHR, NULL, &setup_std };
        VkVideoReferenceSlotInfoKHR setup_slot = { VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &setup_h264, setup, &dpb_pics[setup] };
        VkVideoDecodeH264PictureInfoKHR h264_pic = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H264_PICTURE_INFO_KHR, NULL, &pictures[i],
                                                     slice_counts[i], slice_offsets[i] };
        VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &h264_pic, 0, bits.buffer, offsets[i], sizes[i],
                                    { VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, out_view[i] },
                                    pictures[i].flags.is_reference ? &setup_slot : NULL, ref_count, refs };
        p_vkCmdDecodeVideoKHR(cb, &di);
        if (pictures[i].flags.is_reference) {
            ref_std[setup] = setup_std;
            slot_used[setup] = 1;
            next_slot = (next_slot + 1) % DPB_SLOTS;
        }
    }
    VkVideoEndCodingInfoKHR end = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    p_vkCmdEndVideoCodingKHR(cb, &end);

    for (int i = 0; i < FRAMES; i++) {
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR,
               VK_PIPELINE_STAGE_2_TRANSFER_BIT);
        VkDeviceSize base = (VkDeviceSize)i * W * H * 3 / 2;
        VkBufferImageCopy regions[2] = {
            { base, 0, 0, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } },
            { base + W * H, 0, 0, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W / 2, H / 2, 1 } },
        };
        vkCmdCopyImageToBuffer(cb, out_image[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 2, regions);
    }
    vkctx_submit(&c, cb);

    /* Picture i, in decode order, is source frame e.source[i]. */
    char name[96];
    for (int i = 0; i < e.count; i++) {
        const uint8_t *y = (const uint8_t *)readback.map + (size_t)i * W * H * 3 / 2, *uv = y + W * H;
        int t = e.source[i];
        double dy = 0, dc = 0;
        for (int yy = 0; yy < H; yy++)
            for (int x = 0; x < W; x++) dy += fabs((double)y[yy * W + x] - frame_y(t, x, yy));
        for (int yy = 0; yy < H / 2; yy++)
            for (int x = 0; x < W / 2; x++)
                dc += fabs((double)uv[yy * W + 2 * x] - frame_cb(t, x, yy)) + fabs((double)uv[yy * W + 2 * x + 1] - frame_cr(t, x, yy));
        dy /= W * H;
        dc /= W * H / 2;
        int ok = dy < 4 && dc < 4;
        if (!ok) printf("picture %d (frame %d%s): mean luma error %.2f, chroma %.2f\n", i, t, pictures[i].flags.IdrPicFlag ? ", IDR" : "", dy, dc);
        snprintf(name, sizeof(name), "picture %d (frame %d) close to its source", i, t);
        EXPECT_EQ(name, ok, 1);
    }

    p_vkDestroyVideoSessionParametersKHR(c.device, params, NULL);
    p_vkDestroyVideoSessionKHR(c.device, session, NULL);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
