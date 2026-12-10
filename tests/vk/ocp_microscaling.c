/* GPU test: VK_EXT_shader_ocp_microscaling_types. FP4 (E2M1), FP6 (E2M3 and E3M2), E8M0 and MXINT8 values are their
 * bits in MSL, and convert in software. Vulkan converts from them only, and makes FP4 and FP6 values from integers'
 * bits (OpBitcastExtractEXT) or by bitcasting vectors of them to and from integers (pack and unpack). Checks, against
 * a reference here from the formats' definitions (OCP Microscaling Formats v1.0):
 *   - the extension and its features;
 *   - every E8M0 and MXINT8 code, from a storage buffer, to float, half and bfloat16 (ocp_microscaling_values.comp);
 *   - every FP4 and FP6 code extracted from bytes at every offset (signed and unsigned, scalar and vector), and from
 *     16-, 32-, 64-bit, signed and vector integers (ocp_microscaling_wide.spvasm);
 *   - bitcasts between a float and MXINT8 x4, and a half and FP4 E2M1 x4 (both ways), and a half and E8M0 x2;
 *   - conversions of each type to E4M3 and E5M2, with and without saturation;
 *   - stores of E8M0 and MXINT8 values, values from bits and bits from values;
 *   - FP4 and FP6 vectors unpacked from and packed into integers;
 *   - FP4 values in a function variable array, a select between FP6 values, and constants of every type.
 *   ocp_microscaling <dir with ocp_microscaling_values_comp.spv and ocp_microscaling_wide_spvasm.spv> */
#include "vkcommon.h"
#include <math.h>

#ifndef VK_EXT_shader_ocp_microscaling_types
#define VK_EXT_SHADER_OCP_MICROSCALING_TYPES_EXTENSION_NAME "VK_EXT_shader_ocp_microscaling_types"
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OCP_MICROSCALING_TYPES_FEATURES_EXT ((VkStructureType)1000672000)
typedef struct VkPhysicalDeviceShaderOCPMicroscalingTypesFeaturesEXT {
    VkStructureType sType;
    void *pNext;
    VkBool32 shaderFloat4;
    VkBool32 shaderFloat6;
    VkBool32 shaderFloat8UnsignedE8M0;
    VkBool32 shaderMXInt8;
} VkPhysicalDeviceShaderOCPMicroscalingTypesFeaturesEXT;
#endif

#define NWORDS 1024
#define NDEC 8192
#define NMISC 4096

static int has_extension(struct vkctx *c, const char *name)
{
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(c->physical, NULL, &n, NULL);
    VkExtensionProperties *e = calloc(n, sizeof(*e));
    vkEnumerateDeviceExtensionProperties(c->physical, NULL, &n, e);
    int found = 0;
    for (uint32_t i = 0; i < n; i++)
        found |= !strcmp(e[i].extensionName, name);
    free(e);
    return found;
}

/* The reference. FP4 and FP6 have a sign, ebits of exponent with a bias, and mbits of mantissa; no infinities or NaN. */
static float small_float(uint32_t v, int ebits, int mbits, int bias)
{
    uint32_t m = v & ((1u << mbits) - 1), e = (v >> mbits) & ((1u << ebits) - 1);
    float r = e ? ldexpf(1.0f + (float)m / (float)(1u << mbits), (int)e - bias) : ldexpf((float)m, 1 - bias - mbits);
    return (v >> (ebits + mbits)) & 1 ? -r : r;
}
static float e2m1(uint32_t v) { return small_float(v & 15, 2, 1, 1); }
static float e2m3(uint32_t v) { return small_float(v & 63, 2, 3, 1); }
static float e3m2(uint32_t v) { return small_float(v & 63, 3, 2, 3); }
/* E8M0: 2^(code - 127), no sign or zero; 0xff is NaN. */
static float ue8m0(uint8_t c) { return c == 0xff ? NAN : ldexpf(1.0f, (int)c - 127); }
/* MXINT8: a two's complement integer times 2^-6 (0x80 is -2, which Vulkan leaves undefined). */
static float mxint8(uint8_t c) { return (float)(int8_t)c / 64.0f; }

/* FP8, and rounding to nearest even by search among each format's values, as in float8.c. */
enum fmt { E4M3, E5M2 };
static const uint8_t max_code[2] = { 0x7e, 0x7b };
static float fp8(enum fmt f, uint8_t c)
{
    float s = (c & 0x80) ? -1.0f : 1.0f;
    if (f == E4M3) {
        int e = (c >> 3) & 15, m = c & 7;
        if (e == 15 && m == 7) return NAN;
        return s * (e ? ldexpf(1.0f + m / 8.0f, e - 7) : ldexpf((float)m, -9));
    }
    int e = (c >> 2) & 31, m = c & 3;
    if (e == 31) return m ? NAN : s * INFINITY;
    return s * (e ? ldexpf(1.0f + m / 4.0f, e - 15) : ldexpf((float)m, -16));
}
static double beyond_max(enum fmt f) { return f == E4M3 ? 480.0 : 65536.0; }
static uint8_t encode(enum fmt f, float x, int saturate)
{
    if (isnan(x)) return 0xff;
    uint8_t s = signbit(x) ? 0x80 : 0;
    double a = fabs((double)x);
    int best = -1;
    double best_d = 0;
    for (int c = 0; c <= max_code[f] + 1; c++) {
        double v = c <= max_code[f] ? (double)fp8(f, (uint8_t)c) : beyond_max(f);
        double d = fabs(a - v);
        if (best < 0 || d < best_d || (d == best_d && !(c & 1))) { best = c; best_d = d; }
    }
    if (isinf(x) || a > beyond_max(f) || best > max_code[f]) {
        if (saturate) return s | max_code[f];
        return f == E4M3 ? 0xff : (s | 0x7c);
    }
    return s | (uint8_t)best;
}
static int same_code(enum fmt f, uint8_t got, uint8_t want)
{
    return want == 0xff ? isnan(fp8(f, got)) : got == want;
}

/* The same float, NaN for NaN, and -0 for -0. */
static int same(float got, float want) { return isnan(want) ? isnan(got) : !memcmp(&got, &want, 4); }

static float half_of(float x) { return (float)(_Float16)x; }

static uint32_t lcg = 12345;
static uint32_t next_random(void) { lcg = lcg * 1664525u + 1013904223u; return lcg; }

static int check(const char *what, int wrong, int total)
{
    printf("%s: %d of %d wrong\n", what, wrong, total);
    EXPECT_EQ(what, wrong, 0);
    return wrong;
}

/* Counts and shows the first few differences of a float result from the reference. */
#define CHECK_FLOATS(what, count, got_expr, want_expr) do { \
    int wrong_ = 0; \
    for (uint32_t i = 0; i < (count); i++) { \
        float g_ = (got_expr), w_ = (want_expr); \
        if (!same(g_, w_) && wrong_++ < 4) printf("  %s [%u]: %a, want %a\n", what, i, g_, w_); \
    } \
    check(what, wrong_, (count)); \
} while (0)

static VkPipeline pipeline(struct vkctx *c, VkPipelineLayout pl, const char *dir, const char *shader)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, shader);
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, vkctx_shader(c, path), "main", NULL }, pl };
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &cpi, NULL, &p);
    if (r != VK_SUCCESS) {
        printf("%s: vkCreateComputePipelines = %d\n", shader, r);
        failures++;
        return VK_NULL_HANDLE;
    }
    return p;
}

/* Runs a shader once on the five buffers, bound in order. */
static void dispatch(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, VkPipeline p, struct vkbuf *bufs,
                     uint32_t groups)
{
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c->device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
    VkDescriptorSet ds;
    CHECK(vkAllocateDescriptorSets(c->device, &dai, &ds));
    VkDescriptorBufferInfo bi[5];
    for (uint32_t i = 0; i < 5; i++)
        bi[i] = (VkDescriptorBufferInfo){ bufs[i].buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, ds, 0, 0, 5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, bi };
    vkUpdateDescriptorSets(c->device, 1, &w, 0, NULL);
    VkCommandBuffer cb = vkctx_begin(c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cb, groups, 1, 1);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkctx_submit(c, cb);
    vkDestroyDescriptorPool(c->device, dp, NULL);
}

/* Sets bits [shift, shift + width) of *w to code. */
static void set_field(uint32_t *w, uint32_t shift, uint32_t width, uint32_t code)
{
    uint32_t mask = ((1u << width) - 1) << shift;
    *w = (*w & ~mask) | ((code << shift) & mask);
}

static void test_values(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, const char *dir)
{
    VkPipeline p = pipeline(c, pl, dir, "ocp_microscaling_values_comp.spv");
    if (!p) return;
    struct vkbuf b[5] = {
        vkctx_buffer(c, 1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, 1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, NDEC * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, NMISC, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, NWORDS * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
    };
    uint8_t *codes = b[0].map, *scales = b[1].map, *misc = b[3].map;
    const float *dec = b[2].map;
    uint32_t *words = b[4].map;
    for (int i = 0; i < 256; i++)
        codes[i] = scales[i] = scales[256 + i] = (uint8_t)i;
    for (int i = 256; i < 1024; i++)
        codes[i] = (uint8_t)next_random();
    for (int i = 0; i < NWORDS; i++)
        words[i] = next_random();
    /* Each FP4 and FP6 code, at each offset in a byte of a word. */
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t shift = (i & 3) * 8;
        set_field(&words[i], shift + (i >> 2) % 5, 4, i & 15);
        set_field(&words[256 + i], shift + (i >> 2) % 3, 6, i & 63);
        set_field(&words[512 + i], shift + (i >> 2) % 3, 6, i & 63);
    }
    dispatch(c, pl, dsl, p, b, 4);

    CHECK_FLOATS("E8M0 codes to float", 256, dec[i], ue8m0((uint8_t)i));
    CHECK_FLOATS("MXINT8 codes to float", 256, dec[256 + i], i == 0x80 ? dec[256 + i] : mxint8((uint8_t)i));
    CHECK_FLOATS("E8M0 codes to half", 256, dec[512 + i], half_of(ue8m0((uint8_t)i)));
    CHECK_FLOATS("MXINT8 codes to half", 256, dec[768 + i], i == 0x80 ? dec[768 + i] : half_of(mxint8((uint8_t)i)));
    CHECK_FLOATS("E8M0 codes to bfloat16", 256, dec[1024 + i], ue8m0((uint8_t)i));
#define BYTE_FIELD(w, i, width) ((((w) >> ((i & 3) * 8)) & 0xff) >> ((i >> 2) % (width == 4 ? 5 : 3)))
    CHECK_FLOATS("FP4 E2M1 from a byte", 256, dec[1280 + i], e2m1(BYTE_FIELD(words[i], i, 4)));
    CHECK_FLOATS("FP6 E2M3 from a byte", 256, dec[1536 + i], e2m3(BYTE_FIELD(words[256 + i], i, 6)));
    CHECK_FLOATS("FP6 E3M2 from a signed byte", 256, dec[1792 + i], e3m2(BYTE_FIELD(words[512 + i], i, 6)));
    CHECK_FLOATS("FP4 E2M1 vector from bytes", 1024, dec[2048 + i], e2m1(((i / 4 + i % 4) & 255) >> ((i / 4) & 1) * 4));
    CHECK_FLOATS("FP6 E3M2 vector from signed bytes", 512, dec[3072 + i],
                 e3m2(((words[i / 2] >> (i & 1) * 8) & 0xff) >> (i / 2) % 3));
    CHECK_FLOATS("E8M0 vector to float", 1024, dec[3584 + i], ue8m0((uint8_t)(i / 4 + i % 4)));

    int wrong[8] = { 0 };
    static const char *names[8] = { "E8M0 to E4M3", "E8M0 to E4M3, saturated", "E8M0 to E5M2", "MXINT8 to E4M3",
                                    "MXINT8 to E5M2, saturated", "FP6 E2M3 to E5M2", "FP6 E3M2 to E4M3", "FP4 E2M1 to E5M2" };
    for (uint32_t i = 0; i < 256; i++) {
        float s = ue8m0((uint8_t)i), m = mxint8((uint8_t)i);
        float f6a = e2m3(BYTE_FIELD(words[256 + i], i, 6)), f6b = e3m2(BYTE_FIELD(words[512 + i], i, 6));
        float f4 = e2m1(BYTE_FIELD(words[i], i, 4));
        uint8_t want[8] = { encode(E4M3, s, 0), encode(E4M3, s, 1), encode(E5M2, s, 0), encode(E4M3, m, 0),
                            encode(E5M2, m, 1), encode(E5M2, f6a, 0), encode(E4M3, f6b, 0), encode(E5M2, f4, 0) };
        enum fmt f[8] = { E4M3, E4M3, E5M2, E4M3, E5M2, E5M2, E4M3, E5M2 };
        for (int k = 0; k < 8; k++) {
            if ((k == 3 || k == 4) && i == 0x80) continue;
            uint8_t got = misc[256 * k + i];
            if (!same_code(f[k], got, want[k]) && wrong[k]++ < 4) printf("  %s [%u]: 0x%02x, want 0x%02x\n", names[k], i, got, want[k]);
        }
    }
    for (int k = 0; k < 8; k++)
        check(names[k], wrong[k], 256);

    int wrong_store = 0, wrong_bits = 0, wrong_pack2 = 0, wrong_pack4 = 0, wrong_pack16 = 0;
    for (uint32_t i = 0; i < 256; i++) {
        if (scales[512 + i] != 255 - i && wrong_store++ < 4) printf("  E8M0 store [%u]: 0x%02x\n", i, scales[512 + i]);
        if (scales[768 + i] != (i ^ 0x5a) && wrong_store++ < 4) printf("  MXINT8 store [%u]: 0x%02x\n", i, scales[768 + i]);
        if (misc[2048 + i] != (uint8_t)(2 * i) && wrong_bits++ < 4) printf("  bits [%u]: 0x%02x\n", i, misc[2048 + i]);
        uint8_t packed = (uint8_t)((i >> 4) | (((i + 1) & 15) << 4));
        if (misc[2304 + i] != packed && wrong_pack2++ < 4) printf("  FP4 pack [%u]: 0x%02x, want 0x%02x\n", i, misc[2304 + i], packed);
        uint32_t v = codes[256 + 3 * i] | (uint32_t)codes[256 + 3 * i + 1] << 8 | (uint32_t)codes[256 + 3 * i + 2] << 16;
        uint32_t r = (v >> 18 & 63) | (v >> 12 & 63) << 6 | (v >> 6 & 63) << 12 | (v & 63) << 18;
        for (int k = 0; k < 3; k++)
            if (misc[2560 + 3 * i + k] != (uint8_t)(r >> 8 * k) && wrong_pack4++ < 4)
                printf("  FP6 pack [%u] byte %d: 0x%02x, want 0x%02x\n", i, k, misc[2560 + 3 * i + k], (uint8_t)(r >> 8 * k));
        if (misc[3328 + i] != (uint8_t)(words[768 + i] >> 8) && wrong_pack16++ < 4) printf("  FP4 x4 pack [%u]: 0x%02x\n", i, misc[3328 + i]);
    }
    check("E8M0 and MXINT8 stores", wrong_store, 512);
    check("E8M0 and MXINT8 bits", wrong_bits, 256);
    CHECK_FLOATS("FP4 E2M1 unpacked from a byte", 512, dec[4608 + i], e2m1(((i / 2) >> (i & 1) * 4) & 15));
    check("FP4 E2M1 packed into a byte", wrong_pack2, 256);
    CHECK_FLOATS("FP6 E3M2 unpacked from three bytes", 1024, dec[5120 + i],
                 e3m2((codes[256 + 3 * (i / 4)] | (uint32_t)codes[256 + 3 * (i / 4) + 1] << 8 |
                       (uint32_t)codes[256 + 3 * (i / 4) + 2] << 16) >> 6 * (i % 4)));
    check("FP6 E2M3 packed into three bytes", wrong_pack4, 768);
    check("FP4 E2M1 x4 unpacked and packed", wrong_pack16, 256);
    CHECK_FLOATS("FP4 E2M1 array", 256, dec[6400 + i], e2m1((i * 7) & 15));
    CHECK_FLOATS("FP6 E2M3 select", 256, dec[6656 + i],
                 (i & 1) ? e2m3(BYTE_FIELD(words[256 + i], i, 6)) : e2m3((i >> 2) & 63));

    static const float k[12] = { -3.0f, 0.5f, 6.0f, -0.0f, 7.5f, -0.125f, 0.875f, 1.25f, 28.0f, -0.0625f, 0.1875f, -5.0f };
    static const uint8_t kbits[8] = { 127, 125, 227, 0, 127, 0xa0, 1, 0xe0 };
    CHECK_FLOATS("FP4 and FP6 constants", 12, dec[6144 + i], k[i]);
    int wrong_const = 0;
    for (int i = 0; i < 8; i++)
        if (misc[3584 + i] != kbits[i] && wrong_const++ < 4) printf("  %s constant %d: 0x%02x, want 0x%02x\n", i < 4 ? "E8M0" : "MXINT8", i & 3, misc[3584 + i], kbits[i]);
    check("E8M0 and MXINT8 constants", wrong_const, 8);
    vkDestroyPipeline(c->device, p, NULL);
}

static void test_wide(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, const char *dir)
{
    VkPipeline p = pipeline(c, pl, dir, "ocp_microscaling_wide_spvasm.spv");
    if (!p) return;
    struct vkbuf b[5] = {
        vkctx_buffer(c, 1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, 1024, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, NDEC * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, NMISC, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, NWORDS * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
    };
    const float *dec = b[2].map;
    uint32_t *words = b[4].map;
    for (int i = 0; i < NWORDS; i++)
        words[i] = next_random();
    dispatch(c, pl, dsl, p, b, 4);

    CHECK_FLOATS("FP4 E2M1 from a uint", 256, dec[i], e2m1(words[i] >> i % 29));
    CHECK_FLOATS("FP6 E2M3 from a uint", 256, dec[256 + i], e2m3(words[256 + i] >> i % 27));
    CHECK_FLOATS("FP6 E3M2 from a ushort", 256, dec[512 + i], e3m2((words[512 + i] & 0xffff) >> i % 11));
    CHECK_FLOATS("FP4 E2M1 from a ulong", 256, dec[768 + i],
                 e2m1((uint32_t)((words[i] | (uint64_t)words[256 + i] << 32) >> (i * 7) % 61)));
    CHECK_FLOATS("FP6 E2M3 vector from uints", 512, dec[1024 + i], e2m3(words[(i & 1) * 256 + i / 2] >> (i / 2) % 27));
    CHECK_FLOATS("FP4 E2M1 from an int", 256, dec[1536 + i], e2m1(words[512 + i] >> 28));
    CHECK_FLOATS("float bitcast to MXINT8 x4", 1024, dec[1792 + i],
                 ((words[i / 4] >> 8 * (i % 4)) & 0xff) == 0x80 ? dec[1792 + i] : mxint8((uint8_t)(words[i / 4] >> 8 * (i % 4))));
    int wrong_back = 0;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t got;
        memcpy(&got, &dec[2816 + i], 4);
        if (got != words[i] && wrong_back++ < 4) printf("  MXINT8 x4 bitcast to float [%u]: 0x%08x, want 0x%08x\n", i, got, words[i]);
    }
    check("MXINT8 x4 bitcast to float", wrong_back, 256);
    CHECK_FLOATS("half bitcast to E8M0 x2", 512, dec[3072 + i], ue8m0((uint8_t)(words[256 + i / 2] >> 8 * (i % 2))));
    CHECK_FLOATS("half bitcast to FP4 E2M1 x4", 1024, dec[3584 + i], e2m1(words[512 + i / 4] >> 4 * (i % 4)));
    const uint32_t *halves = b[3].map;
    int wrong_half = 0;
    for (uint32_t i = 0; i < 256; i++)
        if (halves[i] != (words[512 + i] & 0xffff) && wrong_half++ < 4) printf("  FP4 E2M1 x4 bitcast to half [%u]: 0x%04x\n", i, halves[i]);
    check("FP4 E2M1 x4 bitcast to half", wrong_half, 256);
    vkDestroyPipeline(c->device, p, NULL);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    struct vkctx probe;
    vkctx_init(&probe, NULL, NULL, 0);
    int offered = has_extension(&probe, VK_EXT_SHADER_OCP_MICROSCALING_TYPES_EXTENSION_NAME);
    EXPECT_EQ("VK_EXT_shader_ocp_microscaling_types is offered", offered, 1);
    if (!offered) {
        printf("FAIL (%d failures)\n", failures);
        return 1;
    }
    VkPhysicalDeviceShaderOCPMicroscalingTypesFeaturesEXT ocp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OCP_MICROSCALING_TYPES_FEATURES_EXT };
    VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &ocp };
    vkGetPhysicalDeviceFeatures2(probe.physical, &query);
    printf("shaderFloat4 %u, shaderFloat6 %u, shaderFloat8UnsignedE8M0 %u, shaderMXInt8 %u\n", ocp.shaderFloat4,
           ocp.shaderFloat6, ocp.shaderFloat8UnsignedE8M0, ocp.shaderMXInt8);
    EXPECT_EQ("shaderFloat4", ocp.shaderFloat4, 1);
    EXPECT_EQ("shaderFloat6", ocp.shaderFloat6, 1);
    EXPECT_EQ("shaderFloat8UnsignedE8M0", ocp.shaderFloat8UnsignedE8M0, 1);
    EXPECT_EQ("shaderMXInt8", ocp.shaderMXInt8, 1);
    vkDestroyCommandPool(probe.device, probe.pool, NULL);
    vkDestroyDevice(probe.device, NULL);
    vkDestroyInstance(probe.instance, NULL);

    struct vkctx c;
    VkPhysicalDeviceShaderOCPMicroscalingTypesFeaturesEXT eocp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_OCP_MICROSCALING_TYPES_FEATURES_EXT };
    eocp.shaderFloat4 = eocp.shaderFloat6 = eocp.shaderFloat8UnsignedE8M0 = eocp.shaderMXInt8 = VK_TRUE;
    VkPhysicalDeviceShaderFloat8FeaturesEXT ef8 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT, &eocp };
    ef8.shaderFloat8 = VK_TRUE;
    VkPhysicalDeviceShaderBfloat16FeaturesKHR ebf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_BFLOAT16_FEATURES_KHR, &ef8 };
    ebf.shaderBFloat16Type = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &ebf };
    f12.shaderFloat16 = VK_TRUE;
    f12.shaderInt8 = VK_TRUE;
    f12.storageBuffer8BitAccess = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12 };
    f2.features.shaderInt16 = VK_TRUE;
    f2.features.shaderInt64 = VK_TRUE;
    const char *exts[] = { VK_EXT_SHADER_OCP_MICROSCALING_TYPES_EXTENSION_NAME, VK_EXT_SHADER_FLOAT8_EXTENSION_NAME,
                           VK_KHR_SHADER_BFLOAT16_EXTENSION_NAME };
    vkctx_init(&c, &f2, exts, 3);

    VkDescriptorSetLayoutBinding b[5];
    for (int i = 0; i < 5; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 5, b };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));

    test_values(&c, pl, dsl, dir);
    test_wide(&c, pl, dsl, dir);

    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
