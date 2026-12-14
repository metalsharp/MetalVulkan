/* GPU test: Vulkan Video H.265 decoding (VK_KHR_video_decode_h265), with VK_KHR_video_maintenance1 and 2.
 * VideoToolbox's encoder makes a Main and a Main 10 stream with B frames from moving test frames; the test parses their
 * parameter sets into the Std structs, decodes every picture in decode order into an output image of its own and compares
 * each with its frame. Every other picture brings its parameter sets inline. Also checks the queries. */
// LDFLAGS: -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework CoreFoundation
#include "vkcommon.h"
#include <math.h>
#include <VideoToolbox/VideoToolbox.h>

#define W 256
#define H 128
#define FRAMES 12
#define DPB_SLOTS 6

/* ---- Test frames (video range, as 8 bits) ---- */

static double frame_y(int t, int x, int y)
{
    double v = 120 + 50 * sin((x + 4 * t) / 13.0) + 30 * cos((y - 3 * t) / 9.0);
    if (x >= 40 + 6 * t && x < 90 + 6 * t && y >= 30 && y < 80) v = 220;   /* a moving box */
    return fmax(16, fmin(235, v));
}
static double frame_cb(int t, int x, int y) { return 128 + 40 * sin((x + y + 5 * t) / 17.0); }
static double frame_cr(int t, int x, int y) { return 128 + 40 * cos((x - y + 3 * t) / 11.0); }

static void put(void *row, int i, double v, int ten)
{
    if (ten) ((uint16_t *)row)[i] = (uint16_t)((int)(v * 4) << 6);
    else ((uint8_t *)row)[i] = (uint8_t)v;
}
static double get(const void *data, size_t i, int ten) { return ten ? (((const uint16_t *)data)[i] >> 6) / 4.0 : ((const uint8_t *)data)[i]; }

/* ---- Encoding with VideoToolbox ---- */

struct encoded {
    uint8_t *data[FRAMES * 2];
    size_t size[FRAMES * 2];
    int source[FRAMES * 2];
    int count;
    CMFormatDescriptionRef format;
};

static void encoded_frame(void *refcon, void *source, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample)
{
    struct encoded *e = refcon;
    if (status != noErr || !sample || e->count >= FRAMES) return;
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    size_t n = CMBlockBufferGetDataLength(block);
    e->data[e->count] = malloc(n);
    CMBlockBufferCopyDataBytes(block, 0, n, e->data[e->count]);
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

static int encode(struct encoded *e, int ten)
{
    VTCompressionSessionRef s;
    if (VTCompressionSessionCreate(NULL, W, H, kCMVideoCodecType_HEVC, NULL, NULL, NULL, encoded_frame, e, &s) != noErr) return 0;
    VTSessionSetProperty(s, kVTCompressionPropertyKey_ProfileLevel, ten ? kVTProfileLevel_HEVC_Main10_AutoLevel : kVTProfileLevel_HEVC_Main_AutoLevel);
    VTSessionSetProperty(s, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanTrue);
    VTSessionSetProperty(s, kVTCompressionPropertyKey_RealTime, kCFBooleanFalse);
    set_number(s, kVTCompressionPropertyKey_AverageBitRate, 6000000);
    set_number(s, kVTCompressionPropertyKey_MaxKeyFrameInterval, 100);
    VTCompressionSessionPrepareToEncodeFrames(s);
    for (int t = 0; t < FRAMES; t++) {
        CVPixelBufferRef pb;
        CVPixelBufferCreate(NULL, W, H, ten ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, NULL, &pb);
        CVPixelBufferLockBaseAddress(pb, 0);
        uint8_t *py = CVPixelBufferGetBaseAddressOfPlane(pb, 0), *pc = CVPixelBufferGetBaseAddressOfPlane(pb, 1);
        size_t sy = CVPixelBufferGetBytesPerRowOfPlane(pb, 0), sc = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) put(py + y * sy, x, frame_y(t, x, y), ten);
        for (int y = 0; y < H / 2; y++)
            for (int x = 0; x < W / 2; x++) { put(pc + y * sc, 2 * x, frame_cb(t, x, y), ten); put(pc + y * sc, 2 * x + 1, frame_cr(t, x, y), ten); }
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
    for (size_t i = 2; i < n && b->n < sizeof(b->d); i++) {   /* skips the NAL header */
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

struct params {
    StdVideoH265VideoParameterSet vps;
    StdVideoH265SequenceParameterSet sps;
    StdVideoH265PictureParameterSet pps;
    StdVideoH265ProfileTierLevel vps_ptl, sps_ptl;
    StdVideoH265DecPicBufMgr vps_dpb, sps_dpb;
    StdVideoH265ShortTermRefPicSet rps[64];
    StdVideoH265LongTermRefPicsSps lt;
    StdVideoH265SequenceParameterSetVui vui;
};

static void profile_tier_level(struct bits *b, StdVideoH265ProfileTierLevel *p, int sub_layers)
{
    static const uint8_t levels[] = { 30, 60, 63, 90, 93, 120, 123, 150, 153, 156, 180, 183, 186 };
    u(b, 2);
    p->flags.general_tier_flag = u(b, 1);
    p->general_profile_idc = (StdVideoH265ProfileIdc)u(b, 5);
    u(b, 32);
    p->flags.general_progressive_source_flag = u(b, 1);
    p->flags.general_interlaced_source_flag = u(b, 1);
    p->flags.general_non_packed_constraint_flag = u(b, 1);
    p->flags.general_frame_only_constraint_flag = u(b, 1);
    u(b, 32);
    u(b, 12);
    uint32_t level = u(b, 8), present[8] = { 0 };
    for (uint32_t i = 0; i < sizeof(levels); i++) if (levels[i] == level) p->general_level_idc = (StdVideoH265LevelIdc)i;
    for (int i = 0; i < sub_layers; i++) present[i] = u(b, 2);
    if (sub_layers) for (int i = sub_layers; i < 8; i++) u(b, 2);
    for (int i = 0; i < sub_layers; i++) {
        if (present[i] & 2) { u(b, 32); u(b, 32); u(b, 24); }
        if (present[i] & 1) u(b, 8);
    }
}

static uint32_t ordering(struct bits *b, StdVideoH265DecPicBufMgr *m, int sub_layers)
{
    uint32_t all = u(b, 1);
    for (int i = all ? 0 : sub_layers; i <= sub_layers; i++) {
        m->max_dec_pic_buffering_minus1[i] = ue(b);
        m->max_num_reorder_pics[i] = ue(b);
        m->max_latency_increase_plus1[i] = ue(b);
    }
    return all;
}

static int parse_vps(struct params *p, const uint8_t *nal, size_t n)
{
    struct bits b;
    rbsp(&b, nal, n);
    p->vps.vps_video_parameter_set_id = u(&b, 4);
    u(&b, 8);
    p->vps.vps_max_sub_layers_minus1 = u(&b, 3);
    p->vps.flags.vps_temporal_id_nesting_flag = u(&b, 1);
    u(&b, 16);
    profile_tier_level(&b, &p->vps_ptl, p->vps.vps_max_sub_layers_minus1);
    p->vps.flags.vps_sub_layer_ordering_info_present_flag = ordering(&b, &p->vps_dpb, p->vps.vps_max_sub_layers_minus1);
    p->vps.pProfileTierLevel = &p->vps_ptl;
    p->vps.pDecPicBufMgr = &p->vps_dpb;
    return 1;
}

static int parse_sps(struct params *p, const uint8_t *nal, size_t n)
{
    StdVideoH265SequenceParameterSet *s = &p->sps;
    int deltas[64] = { 0 };
    struct bits b;
    rbsp(&b, nal, n);
    s->sps_video_parameter_set_id = u(&b, 4);
    s->sps_max_sub_layers_minus1 = u(&b, 3);
    s->flags.sps_temporal_id_nesting_flag = u(&b, 1);
    profile_tier_level(&b, &p->sps_ptl, s->sps_max_sub_layers_minus1);
    s->pProfileTierLevel = &p->sps_ptl;
    s->sps_seq_parameter_set_id = ue(&b);
    s->chroma_format_idc = (StdVideoH265ChromaFormatIdc)ue(&b);
    s->pic_width_in_luma_samples = ue(&b);
    s->pic_height_in_luma_samples = ue(&b);
    s->flags.conformance_window_flag = u(&b, 1);
    if (s->flags.conformance_window_flag) {
        s->conf_win_left_offset = ue(&b);
        s->conf_win_right_offset = ue(&b);
        s->conf_win_top_offset = ue(&b);
        s->conf_win_bottom_offset = ue(&b);
    }
    s->bit_depth_luma_minus8 = ue(&b);
    s->bit_depth_chroma_minus8 = ue(&b);
    s->log2_max_pic_order_cnt_lsb_minus4 = ue(&b);
    s->flags.sps_sub_layer_ordering_info_present_flag = ordering(&b, &p->sps_dpb, s->sps_max_sub_layers_minus1);
    s->pDecPicBufMgr = &p->sps_dpb;
    s->log2_min_luma_coding_block_size_minus3 = ue(&b);
    s->log2_diff_max_min_luma_coding_block_size = ue(&b);
    s->log2_min_luma_transform_block_size_minus2 = ue(&b);
    s->log2_diff_max_min_luma_transform_block_size = ue(&b);
    s->max_transform_hierarchy_depth_inter = ue(&b);
    s->max_transform_hierarchy_depth_intra = ue(&b);
    s->flags.scaling_list_enabled_flag = u(&b, 1);
    if (s->flags.scaling_list_enabled_flag && u(&b, 1)) { printf("FAIL: the stream has scaling lists, which this test doesn't parse\n"); return 0; }
    s->flags.amp_enabled_flag = u(&b, 1);
    s->flags.sample_adaptive_offset_enabled_flag = u(&b, 1);
    s->flags.pcm_enabled_flag = u(&b, 1);
    if (s->flags.pcm_enabled_flag) {
        s->pcm_sample_bit_depth_luma_minus1 = u(&b, 4);
        s->pcm_sample_bit_depth_chroma_minus1 = u(&b, 4);
        s->log2_min_pcm_luma_coding_block_size_minus3 = ue(&b);
        s->log2_diff_max_min_pcm_luma_coding_block_size = ue(&b);
        s->flags.pcm_loop_filter_disabled_flag = u(&b, 1);
    }
    s->num_short_term_ref_pic_sets = ue(&b);
    s->pShortTermRefPicSet = p->rps;
    for (int i = 0; i < s->num_short_term_ref_pic_sets && i < 64; i++) {
        StdVideoH265ShortTermRefPicSet *r = &p->rps[i];
        if (i) r->flags.inter_ref_pic_set_prediction_flag = u(&b, 1);
        if (r->flags.inter_ref_pic_set_prediction_flag) {
            r->flags.delta_rps_sign = u(&b, 1);
            r->abs_delta_rps_minus1 = ue(&b);
            for (int j = 0; j <= deltas[i - 1]; j++) {
                int used = u(&b, 1), use = used ? 1 : u(&b, 1);
                r->used_by_curr_pic_flag |= used << j;
                r->use_delta_flag |= use << j;
                deltas[i] += use;
            }
        } else {
            r->num_negative_pics = ue(&b);
            r->num_positive_pics = ue(&b);
            for (int j = 0; j < r->num_negative_pics; j++) { r->delta_poc_s0_minus1[j] = ue(&b); r->used_by_curr_pic_s0_flag |= u(&b, 1) << j; }
            for (int j = 0; j < r->num_positive_pics; j++) { r->delta_poc_s1_minus1[j] = ue(&b); r->used_by_curr_pic_s1_flag |= u(&b, 1) << j; }
            deltas[i] = r->num_negative_pics + r->num_positive_pics;
        }
    }
    s->flags.long_term_ref_pics_present_flag = u(&b, 1);
    if (s->flags.long_term_ref_pics_present_flag) {
        s->num_long_term_ref_pics_sps = ue(&b);
        for (int i = 0; i < s->num_long_term_ref_pics_sps; i++) {
            p->lt.lt_ref_pic_poc_lsb_sps[i] = u(&b, s->log2_max_pic_order_cnt_lsb_minus4 + 4);
            p->lt.used_by_curr_pic_lt_sps_flag |= u(&b, 1) << i;
        }
        s->pLongTermRefPicsSps = &p->lt;
    }
    s->flags.sps_temporal_mvp_enabled_flag = u(&b, 1);
    s->flags.strong_intra_smoothing_enabled_flag = u(&b, 1);
    s->flags.vui_parameters_present_flag = u(&b, 1);
    if (s->flags.vui_parameters_present_flag) {
        /* Only what says how to read the samples. */
        StdVideoH265SequenceParameterSetVui *v = &p->vui;
        s->pSequenceParameterSetVui = v;
        v->flags.aspect_ratio_info_present_flag = u(&b, 1);
        if (v->flags.aspect_ratio_info_present_flag) {
            v->aspect_ratio_idc = (StdVideoH265AspectRatioIdc)u(&b, 8);
            if (v->aspect_ratio_idc == 255) { v->sar_width = u(&b, 16); v->sar_height = u(&b, 16); }
        }
        v->flags.overscan_info_present_flag = u(&b, 1);
        if (v->flags.overscan_info_present_flag) v->flags.overscan_appropriate_flag = u(&b, 1);
        v->flags.video_signal_type_present_flag = u(&b, 1);
        if (v->flags.video_signal_type_present_flag) {
            v->video_format = u(&b, 3);
            v->flags.video_full_range_flag = u(&b, 1);
            v->flags.colour_description_present_flag = u(&b, 1);
            if (v->flags.colour_description_present_flag) {
                v->colour_primaries = u(&b, 8);
                v->transfer_characteristics = u(&b, 8);
                v->matrix_coeffs = u(&b, 8);
            }
        }
    }
    return 1;
}

static int parse_pps(struct params *p, const uint8_t *nal, size_t n)
{
    StdVideoH265PictureParameterSet *s = &p->pps;
    struct bits b;
    rbsp(&b, nal, n);
    s->sps_video_parameter_set_id = p->sps.sps_video_parameter_set_id;
    s->pps_pic_parameter_set_id = ue(&b);
    s->pps_seq_parameter_set_id = ue(&b);
    s->flags.dependent_slice_segments_enabled_flag = u(&b, 1);
    s->flags.output_flag_present_flag = u(&b, 1);
    s->num_extra_slice_header_bits = u(&b, 3);
    s->flags.sign_data_hiding_enabled_flag = u(&b, 1);
    s->flags.cabac_init_present_flag = u(&b, 1);
    s->num_ref_idx_l0_default_active_minus1 = ue(&b);
    s->num_ref_idx_l1_default_active_minus1 = ue(&b);
    s->init_qp_minus26 = se(&b);
    s->flags.constrained_intra_pred_flag = u(&b, 1);
    s->flags.transform_skip_enabled_flag = u(&b, 1);
    s->flags.cu_qp_delta_enabled_flag = u(&b, 1);
    if (s->flags.cu_qp_delta_enabled_flag) s->diff_cu_qp_delta_depth = ue(&b);
    s->pps_cb_qp_offset = se(&b);
    s->pps_cr_qp_offset = se(&b);
    s->flags.pps_slice_chroma_qp_offsets_present_flag = u(&b, 1);
    s->flags.weighted_pred_flag = u(&b, 1);
    s->flags.weighted_bipred_flag = u(&b, 1);
    s->flags.transquant_bypass_enabled_flag = u(&b, 1);
    s->flags.tiles_enabled_flag = u(&b, 1);
    s->flags.entropy_coding_sync_enabled_flag = u(&b, 1);
    if (s->flags.tiles_enabled_flag) {
        s->num_tile_columns_minus1 = ue(&b);
        s->num_tile_rows_minus1 = ue(&b);
        s->flags.uniform_spacing_flag = u(&b, 1);
        if (!s->flags.uniform_spacing_flag) {
            for (int i = 0; i < s->num_tile_columns_minus1; i++) s->column_width_minus1[i] = ue(&b);
            for (int i = 0; i < s->num_tile_rows_minus1; i++) s->row_height_minus1[i] = ue(&b);
        }
        s->flags.loop_filter_across_tiles_enabled_flag = u(&b, 1);
    }
    s->flags.pps_loop_filter_across_slices_enabled_flag = u(&b, 1);
    s->flags.deblocking_filter_control_present_flag = u(&b, 1);
    if (s->flags.deblocking_filter_control_present_flag) {
        s->flags.deblocking_filter_override_enabled_flag = u(&b, 1);
        s->flags.pps_deblocking_filter_disabled_flag = u(&b, 1);
        if (!s->flags.pps_deblocking_filter_disabled_flag) { s->pps_beta_offset_div2 = se(&b); s->pps_tc_offset_div2 = se(&b); }
    }
    if (u(&b, 1)) { printf("FAIL: the stream has scaling lists, which this test doesn't parse\n"); return 0; }
    s->flags.lists_modification_present_flag = u(&b, 1);
    s->log2_parallel_merge_level_minus2 = ue(&b);
    s->flags.slice_segment_header_extension_present_flag = u(&b, 1);
    return 1;
}

/* ---- Vulkan ---- */

static VkImage make_image(struct vkctx *c, VkFormat format, VkImageUsageFlags usage, VkImageView *view)
{
    /* VK_KHR_video_maintenance1: an image for any profile. */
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

static void run(struct vkctx *c, int ten)
{
    const char *kind = ten ? "Main 10" : "Main";
    char name[128];
    struct encoded e = { 0 };
    static struct params all[2];
    struct params *p = &all[ten];
    if (!encode(&e, ten)) { printf("FAIL: VideoToolbox could not encode the %s stream\n", kind); failures++; return; }
    for (size_t i = 0, n = 3; i < n; i++) {
        const uint8_t *ps;
        size_t size;
        CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(e.format, i, &ps, &size, &n, NULL);
        int type = (ps[0] >> 1) & 0x3F;
        if (!(type == 32 ? parse_vps(p, ps, size) : type == 33 ? parse_sps(p, ps, size) : type == 34 ? parse_pps(p, ps, size) : 1)) { failures++; return; }
    }
    printf("%s stream: %d frames, %ux%u, %d reference picture sets, decode order:", kind, e.count, p->sps.pic_width_in_luma_samples,
           p->sps.pic_height_in_luma_samples, p->sps.num_short_term_ref_pic_sets);
    for (int i = 0; i < e.count; i++) printf(" %d", e.source[i]);
    printf("\n");

#define DEV(fn) PFN_##fn p_##fn = (PFN_##fn)vkGetDeviceProcAddr(c->device, #fn); if (!p_##fn) { printf("FAIL: missing " #fn "\n"); failures++; return; }
    DEV(vkCreateVideoSessionKHR) DEV(vkCreateVideoSessionParametersKHR) DEV(vkCmdBeginVideoCodingKHR) DEV(vkCmdEndVideoCodingKHR)
    DEV(vkCmdControlVideoCodingKHR) DEV(vkCmdDecodeVideoKHR) DEV(vkDestroyVideoSessionKHR) DEV(vkDestroyVideoSessionParametersKHR)
    PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR getCaps = (PFN_vkGetPhysicalDeviceVideoCapabilitiesKHR)vkGetInstanceProcAddr(c->instance, "vkGetPhysicalDeviceVideoCapabilitiesKHR");
    PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR getFormats = (PFN_vkGetPhysicalDeviceVideoFormatPropertiesKHR)vkGetInstanceProcAddr(c->instance, "vkGetPhysicalDeviceVideoFormatPropertiesKHR");

    VkVideoComponentBitDepthFlagsKHR depth = ten ? VK_VIDEO_COMPONENT_BIT_DEPTH_10_BIT_KHR : VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR;
    VkFormat format = ten ? VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16 : VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    VkVideoDecodeH265ProfileInfoKHR h265_profile = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_PROFILE_INFO_KHR, NULL,
                                                     ten ? STD_VIDEO_H265_PROFILE_IDC_MAIN_10 : STD_VIDEO_H265_PROFILE_IDC_MAIN };
    VkVideoProfileInfoKHR profile = { VK_STRUCTURE_TYPE_VIDEO_PROFILE_INFO_KHR, &h265_profile, VK_VIDEO_CODEC_OPERATION_DECODE_H265_BIT_KHR,
                                      VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, depth, depth };
    VkVideoProfileListInfoKHR profiles = { VK_STRUCTURE_TYPE_VIDEO_PROFILE_LIST_INFO_KHR, NULL, 1, &profile };
    VkVideoDecodeH265CapabilitiesKHR h265_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_CAPABILITIES_KHR };
    VkVideoDecodeCapabilitiesKHR decode_caps = { VK_STRUCTURE_TYPE_VIDEO_DECODE_CAPABILITIES_KHR, &h265_caps };
    VkVideoCapabilitiesKHR caps = { VK_STRUCTURE_TYPE_VIDEO_CAPABILITIES_KHR, &decode_caps };
    EXPECT_EQ("video capabilities", getCaps(c->physical, &profile, &caps), VK_SUCCESS);
    EXPECT_EQ("level 5.1 or above", h265_caps.maxLevelIdc >= STD_VIDEO_H265_LEVEL_IDC_5_1, 1);
    EXPECT_EQ("std version name", strcmp(caps.stdHeaderVersion.extensionName, VK_STD_VULKAN_VIDEO_CODEC_H265_DECODE_EXTENSION_NAME), 0);
    VkPhysicalDeviceVideoFormatInfoKHR format_info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VIDEO_FORMAT_INFO_KHR, &profiles,
                                                       VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT };
    VkVideoFormatPropertiesKHR props = { VK_STRUCTURE_TYPE_VIDEO_FORMAT_PROPERTIES_KHR };
    uint32_t format_count = 1;
    EXPECT_EQ("format query", getFormats(c->physical, &format_info, &format_count, &props), VK_SUCCESS);
    EXPECT_EQ("output format", props.format, format);

    VkImageView out_view[FRAMES], dpb_view[DPB_SLOTS];
    VkImage out_image[FRAMES], dpb_image[DPB_SLOTS];
    for (int i = 0; i < FRAMES; i++) out_image[i] = make_image(c, format, VK_IMAGE_USAGE_VIDEO_DECODE_DST_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &out_view[i]);
    for (int s = 0; s < DPB_SLOTS; s++) dpb_image[s] = make_image(c, format, VK_IMAGE_USAGE_VIDEO_DECODE_DPB_BIT_KHR, &dpb_view[s]);

    /* The bitstream: each picture's slice segments with start codes. */
    size_t total = 0;
    for (int i = 0; i < e.count; i++) total += (e.size[i] + 64 + 255) & ~(size_t)255;
    VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, VK_BUFFER_CREATE_VIDEO_PROFILE_INDEPENDENT_BIT_KHR, total,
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
    VkDeviceSize offsets[FRAMES], sizes[FRAMES];
    uint32_t slice_offsets[FRAMES][8], slice_counts[FRAMES] = { 0 };
    StdVideoDecodeH265PictureInfo pictures[FRAMES];
    memset(pictures, 0, sizeof(pictures));
    size_t at = 0;
    for (int i = 0; i < e.count; i++) {
        uint8_t *dst = (uint8_t *)bits.map + at;
        size_t n = 0;
        pictures[i].sps_video_parameter_set_id = p->sps.sps_video_parameter_set_id;
        pictures[i].pps_seq_parameter_set_id = p->sps.sps_seq_parameter_set_id;
        pictures[i].pps_pic_parameter_set_id = p->pps.pps_pic_parameter_set_id;
        pictures[i].PicOrderCntVal = e.source[i];
        pictures[i].flags.IsReference = 1;
        for (size_t q = 0; q + 4 <= e.size[i];) {
            uint32_t len = (uint32_t)e.data[i][q] << 24 | e.data[i][q + 1] << 16 | e.data[i][q + 2] << 8 | e.data[i][q + 3];
            const uint8_t *nal = e.data[i] + q + 4;
            int type = (nal[0] >> 1) & 0x3F;
            if (type < 32 && slice_counts[i] < 8) {
                slice_offsets[i][slice_counts[i]++] = (uint32_t)n;
                pictures[i].flags.IrapPicFlag = type >= 16 && type <= 23;
                pictures[i].flags.IdrPicFlag = type == 19 || type == 20;
                static const uint8_t start[3] = { 0, 0, 1 };
                memcpy(dst + n, start, 3);
                memcpy(dst + n + 3, nal, len);
                n += 3 + len;
            }
            q += 4 + len;
        }
        offsets[i] = at;
        sizes[i] = n;
        at += (e.size[i] + 64 + 255) & ~(size_t)255;
    }

    VkVideoSessionCreateInfoKHR sci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_CREATE_INFO_KHR, NULL, c->queue_family, VK_VIDEO_SESSION_CREATE_INLINE_SESSION_PARAMETERS_BIT_KHR,
                                        &profile, format, { W, H }, format, DPB_SLOTS, DPB_SLOTS - 1, &caps.stdHeaderVersion };
    VkVideoSessionKHR session;
    CHECK(p_vkCreateVideoSessionKHR(c->device, &sci, NULL, &session));
    VkVideoDecodeH265SessionParametersAddInfoKHR add = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_SESSION_PARAMETERS_ADD_INFO_KHR, NULL, 1, &p->vps, 1, &p->sps, 1, &p->pps };
    VkVideoDecodeH265SessionParametersCreateInfoKHR h265_params = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_SESSION_PARAMETERS_CREATE_INFO_KHR, NULL, 1, 1, 1, &add };
    VkVideoSessionParametersCreateInfoKHR pci = { VK_STRUCTURE_TYPE_VIDEO_SESSION_PARAMETERS_CREATE_INFO_KHR, &h265_params, 0, VK_NULL_HANDLE, session };
    VkVideoSessionParametersKHR params;
    CHECK(p_vkCreateVideoSessionParametersKHR(c->device, &pci, NULL, &params));

    size_t sample = ten ? 2 : 1, frame_size = (size_t)W * H * 3 / 2 * sample;
    struct vkbuf readback = vkctx_buffer(c, FRAMES * frame_size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkCommandBuffer cb = vkctx_begin(c);
    for (int i = 0; i < FRAMES; i++)
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);
    for (int s = 0; s < DPB_SLOTS; s++)
        layout(cb, dpb_image[s], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_VIDEO_DECODE_DPB_KHR, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR);
    VkVideoPictureResourceInfoKHR dpb_pics[DPB_SLOTS];
    StdVideoDecodeH265ReferenceInfo ref_std[DPB_SLOTS];
    VkVideoDecodeH265DpbSlotInfoKHR ref_h265[DPB_SLOTS];
    VkVideoReferenceSlotInfoKHR slots[DPB_SLOTS];
    for (int s = 0; s < DPB_SLOTS; s++) {
        dpb_pics[s] = (VkVideoPictureResourceInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, dpb_view[s] };
        memset(&ref_std[s], 0, sizeof(ref_std[s]));
        ref_h265[s] = (VkVideoDecodeH265DpbSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_DPB_SLOT_INFO_KHR, NULL, &ref_std[s] };
        slots[s] = (VkVideoReferenceSlotInfoKHR){ VK_STRUCTURE_TYPE_VIDEO_REFERENCE_SLOT_INFO_KHR, &ref_h265[s], -1, &dpb_pics[s] };
    }
    VkVideoBeginCodingInfoKHR begin = { VK_STRUCTURE_TYPE_VIDEO_BEGIN_CODING_INFO_KHR, NULL, 0, session, params, DPB_SLOTS, slots };
    p_vkCmdBeginVideoCodingKHR(cb, &begin);
    VkVideoCodingControlInfoKHR reset = { VK_STRUCTURE_TYPE_VIDEO_CODING_CONTROL_INFO_KHR, NULL, VK_VIDEO_CODING_CONTROL_RESET_BIT_KHR };
    p_vkCmdControlVideoCodingKHR(cb, &reset);
    for (int i = 0; i < e.count; i++) {
        int setup = i % DPB_SLOTS;
        VkVideoReferenceSlotInfoKHR refs[DPB_SLOTS];
        uint32_t ref_count = 0;
        for (int s = 0; s < DPB_SLOTS && s < i; s++) {
            if (s == setup) continue;
            refs[ref_count] = slots[s];
            refs[ref_count++].slotIndex = s;
        }
        VkVideoReferenceSlotInfoKHR setup_slot = slots[setup];
        setup_slot.slotIndex = setup;
        VkVideoDecodeH265InlineSessionParametersInfoKHR inline_params = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_INLINE_SESSION_PARAMETERS_INFO_KHR, NULL, &p->vps, &p->sps, &p->pps };
        VkVideoDecodeH265PictureInfoKHR h265_pic = { VK_STRUCTURE_TYPE_VIDEO_DECODE_H265_PICTURE_INFO_KHR, (i & 1) ? &inline_params : NULL, &pictures[i], slice_counts[i], slice_offsets[i] };
        VkVideoDecodeInfoKHR di = { VK_STRUCTURE_TYPE_VIDEO_DECODE_INFO_KHR, &h265_pic, 0, bits.buffer, offsets[i], sizes[i],
                                    { VK_STRUCTURE_TYPE_VIDEO_PICTURE_RESOURCE_INFO_KHR, NULL, { 0, 0 }, { W, H }, 0, out_view[i] }, &setup_slot, ref_count, refs };
        p_vkCmdDecodeVideoKHR(cb, &di);
    }
    VkVideoEndCodingInfoKHR end = { VK_STRUCTURE_TYPE_VIDEO_END_CODING_INFO_KHR };
    p_vkCmdEndVideoCodingKHR(cb, &end);
    for (int i = 0; i < FRAMES; i++) {
        layout(cb, out_image[i], VK_IMAGE_LAYOUT_VIDEO_DECODE_DST_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_VIDEO_DECODE_BIT_KHR, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
        VkBufferImageCopy regions[2] = {
            { i * frame_size, 0, 0, { VK_IMAGE_ASPECT_PLANE_0_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } },
            { i * frame_size + W * H * sample, 0, 0, { VK_IMAGE_ASPECT_PLANE_1_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W / 2, H / 2, 1 } },
        };
        vkCmdCopyImageToBuffer(cb, out_image[i], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 2, regions);
    }
    vkctx_submit(c, cb);

    /* Picture i, in decode order, is source frame e.source[i]. */
    for (int i = 0; i < e.count; i++) {
        const uint8_t *y = (const uint8_t *)readback.map + i * frame_size, *uv = y + W * H * sample;
        int t = e.source[i];
        double dy = 0, dc = 0;
        for (int yy = 0; yy < H; yy++)
            for (int x = 0; x < W; x++) dy += fabs(get(y, yy * W + x, ten) - frame_y(t, x, yy));
        for (int yy = 0; yy < H / 2; yy++)
            for (int x = 0; x < W / 2; x++) dc += fabs(get(uv, yy * W + 2 * x, ten) - frame_cb(t, x, yy)) + fabs(get(uv, yy * W + 2 * x + 1, ten) - frame_cr(t, x, yy));
        dy /= W * H;
        dc /= W * H / 2;
        int ok = dy < 4 && dc < 4;
        if (!ok) printf("%s picture %d (frame %d): mean luma error %.2f, chroma %.2f\n", kind, i, t, dy, dc);
        snprintf(name, sizeof(name), "%s picture %d (frame %d) close to its source", kind, i, t);
        EXPECT_EQ(name, ok, 1);
    }
    p_vkDestroyVideoSessionParametersKHR(c->device, params, NULL);
    p_vkDestroyVideoSessionKHR(c->device, session, NULL);
}

int main(void)
{
    struct vkctx c;
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_video_queue", "VK_KHR_video_decode_queue", "VK_KHR_video_decode_h265",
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
    EXPECT_EQ("queue family 0 decodes H.265", !!(qvideo.videoCodecOperations & VK_VIDEO_CODEC_OPERATION_DECODE_H265_BIT_KHR), 1);
    run(&c, 0);
    run(&c, 1);
    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
