/* GPU test: VK_EXT_shader_float8. FP8 values are their bits in MSL and convert in software; FP8 cooperative
 * matrices hold halfs. Checks:
 *   - the extension, its features, and the cooperative matrix types it adds (E4M3 and E5M2 A and B with FP16 and
 *     FP32 accumulators, and E4M3 and E5M2 accumulators);
 *   - conversions (float8_convert.comp) against a reference here that rounds by searching each format's values:
 *     every code to float, float to E4M3 and E5M2 with and without saturation (every value, the midpoints between
 *     them, values beside those, values out of range, infinities, NaN, tiny values and random ones), half, int and
 *     vector sources, E4M3 and E5M2 to each other, FP8 to int, and FP8 constants;
 *   - D = A * B + C on one subgroup's 8x8 matrices: E4M3 with float accumulation, E5M2 with float16_t, E4M3 stored
 *     column-major times E5M2 read through a uint buffer storing float column-major, and an E4M3 accumulator
 *     starting from a constant matrix;
 *   - a float matrix converted to E4M3 and saturated to E4M3 (stored column-major), and converted to E5M2 and
 *     doubled one component at a time.
 *   float8 <dir with float8_*_comp.spv> */
#include "vkcommon.h"
#include <math.h>

#define DIM 8
#define NVALUES 4096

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

/* The reference: each format's values from its definition (OCP 8-bit floating point, "FP8 Formats for Deep
 * Learning"), and rounding to nearest even by search among them. */
enum fmt { E4M3, E5M2 };
static const uint8_t max_code[2] = { 0x7e, 0x7b };

static float decode(enum fmt f, uint8_t c)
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

/* The value the code after the largest finite one would have with one more exponent: rounding to it overflows. */
static double beyond_max(enum fmt f) { return f == E4M3 ? 480.0 : 65536.0; }

/* Returns the code, or 0xff for "some NaN". */
static uint8_t encode(enum fmt f, float x, int saturate)
{
    if (isnan(x)) return 0xff;
    uint8_t s = signbit(x) ? 0x80 : 0;
    double a = fabs((double)x);
    int best = -1;
    double best_d = 0;
    for (int c = 0; c <= max_code[f] + 1; c++) {
        double v = c <= max_code[f] ? (double)decode(f, (uint8_t)c) : beyond_max(f);
        double d = fabs(a - v);
        if (best < 0 || d < best_d || (d == best_d && !(c & 1))) { best = c; best_d = d; }
    }
    if (isinf(x) || a > beyond_max(f) || best > max_code[f]) {
        if (saturate) return s | max_code[f];
        return f == E4M3 ? 0xff : (s | 0x7c);
    }
    return s | (uint8_t)best;
}

static int is_nan_code(enum fmt f, uint8_t c) { return isnan(decode(f, c)); }

/* Whether got is the reference's code (any NaN where the reference says NaN). */
static int same_code(enum fmt f, uint8_t got, uint8_t want)
{
    return want == 0xff ? is_nan_code(f, got) : got == want;
}

static uint32_t lcg = 12345;
static uint32_t next_random(void) { lcg = lcg * 1664525u + 1013904223u; return lcg; }

static float to_float_bits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static int check(const char *what, int wrong, int total)
{
    printf("%s: %d of %d wrong\n", what, wrong, total);
    EXPECT_EQ(what, wrong, 0);
    return wrong;
}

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

/* Runs a shader once on bufs[0..count), bound in order. */
static void dispatch(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, VkPipeline p,
                     struct vkbuf *bufs, uint32_t count, uint32_t groups)
{
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 5 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c->device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
    VkDescriptorSet ds;
    CHECK(vkAllocateDescriptorSets(c->device, &dai, &ds));
    VkDescriptorBufferInfo bi[5];
    for (uint32_t i = 0; i < count; i++)
        bi[i] = (VkDescriptorBufferInfo){ bufs[i].buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, ds, 0, 0, count, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, bi };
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

static void test_conversions(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, const char *dir)
{
    VkPipeline p = pipeline(c, pl, dir, "float8_convert_comp.spv");
    if (!p) return;
    static float x[NVALUES];
    int n = 0;
    for (int f = 0; f < 2; f++)
        for (int code = 0; code < 256; code++) {
            float v = decode((enum fmt)f, (uint8_t)code);
            if (!isnan(v)) x[n++] = v;
        }
    /* Midpoints between neighbouring values, and the floats beside them, of both signs. */
    for (int f = 0; f < 2; f++)
        for (int code = 0; code <= max_code[f]; code++) {
            double lo = decode((enum fmt)f, (uint8_t)code);
            double hi = code < max_code[f] ? decode((enum fmt)f, (uint8_t)(code + 1)) : beyond_max((enum fmt)f);
            float mid = (float)((lo + hi) / 2);
            float vals[3] = { mid, nextafterf(mid, 0), nextafterf(mid, INFINITY) };
            for (int k = 0; k < 3; k++) { x[n++] = vals[k]; x[n++] = -vals[k]; }
        }
    float special[] = { INFINITY, -INFINITY, NAN, -NAN, 1e30f, -1e30f, 3.4e38f, 449.0f, 463.9f, 464.0f, 464.1f, 479.0f,
                        480.0f, 500.0f, 57344.0f, 61439.0f, 61440.0f, 61441.0f, 65535.0f, 65536.0f, 1e5f, 1e-30f,
                        -1e-30f, 0x1p-10f, 0x1p-11f, 0x1.8p-10f, 0x1p-17f, 0x1p-18f, 0x1.8p-17f, 1e-40f, 0.0f, -0.0f };
    for (unsigned k = 0; k < sizeof(special) / sizeof(special[0]); k++)
        x[n++] = special[k];
    while (n < NVALUES) {
        /* Random values from 2^-20 to 2^20, either sign. */
        uint32_t r = next_random();
        float v = ldexpf(1.0f + (r & 0xffff) / 65536.0f, (int)((r >> 16) % 41) - 20);
        x[n++] = (r >> 31) ? -v : v;
    }

    struct vkbuf b[5] = {
        vkctx_buffer(c, NVALUES * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, NVALUES * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, 512 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, 1024 + 2 * NVALUES + 8, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, 512 * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
    };
    memcpy(b[0].map, x, sizeof(x));
    dispatch(c, pl, dsl, p, b, 5, NVALUES / 64);
    const uint8_t *enc = b[1].map, *misc = b[3].map;
    const float *dec = b[2].map;
    const int32_t *ints = b[4].map;

    int wrong = 0;
    for (int f = 0; f < 2; f++)
        for (int code = 0; code < 256; code++) {
            float got = dec[f * 256 + code], want = decode((enum fmt)f, (uint8_t)code);
            int ok = isnan(want) ? isnan(got) : !memcmp(&got, &want, 4);
            if (!ok && wrong++ < 4) printf("  %s code 0x%02x: %g, want %g\n", f ? "E5M2" : "E4M3", code, got, want);
        }
    check("FP8 codes to float", wrong, 512);

    static const char *names[4] = { "float to E4M3", "float to E4M3, saturated", "float to E5M2", "float to E5M2, saturated" };
    for (int k = 0; k < 4; k++) {
        enum fmt f = k < 2 ? E4M3 : E5M2;
        wrong = 0;
        for (int i = 0; i < NVALUES; i++) {
            uint8_t got = enc[4 * i + k], want = encode(f, x[i], k & 1);
            if (!same_code(f, got, want) && wrong++ < 4) printf("  %s(%a): 0x%02x, want 0x%02x\n", names[k], x[i], got, want);
        }
        check(names[k], wrong, NVALUES);
    }

    int wrong45 = 0, wrong54 = 0, wrong54s = 0, wrong_int = 0, wrong_to_int = 0;
    for (int code = 0; code < 256; code++) {
        float v4 = decode(E4M3, (uint8_t)code), v5 = decode(E5M2, (uint8_t)code);
        if (!same_code(E5M2, misc[code], encode(E5M2, v4, 0)) && wrong45++ < 4) printf("  E4M3 0x%02x to E5M2: 0x%02x\n", code, misc[code]);
        if (!same_code(E4M3, misc[256 + code], encode(E4M3, v5, 0)) && wrong54++ < 4) printf("  E5M2 0x%02x to E4M3: 0x%02x\n", code, misc[256 + code]);
        if (!same_code(E4M3, misc[512 + code], encode(E4M3, v5, 1)) && wrong54s++ < 4) printf("  E5M2 0x%02x saturated to E4M3: 0x%02x\n", code, misc[512 + code]);
        if (!same_code(E4M3, misc[768 + code], encode(E4M3, (float)(code * 4 - 512), 0)) && wrong_int++ < 4)
            printf("  int %d to E4M3: 0x%02x\n", code * 4 - 512, misc[768 + code]);
        if (isfinite(v4) && ints[code] != (int)v4 && wrong_to_int++ < 4) printf("  E4M3 0x%02x to int: %d\n", code, ints[code]);
        if (isfinite(v5) && ints[256 + code] != (int)v5 && wrong_to_int++ < 4) printf("  E5M2 0x%02x to int: %d\n", code, ints[256 + code]);
    }
    check("E4M3 to E5M2", wrong45, 256);
    check("E5M2 to E4M3", wrong54, 256);
    check("E5M2 to E4M3, saturated", wrong54s, 256);
    check("int to E4M3", wrong_int, 256);
    check("FP8 to int", wrong_to_int, 0);

    int wrong_half = 0, wrong_vec = 0;
    static const float scale[4] = { 1.0f, 2.0f, 0.5f, -1.0f };
    for (int i = 0; i < NVALUES; i++) {
        float h = (float)(_Float16)x[i];
        if (!same_code(E4M3, misc[1024 + i], encode(E4M3, h, 0)) && wrong_half++ < 4)
            printf("  half(%a) to E4M3: 0x%02x, want 0x%02x\n", x[i], misc[1024 + i], encode(E4M3, h, 0));
        float v = x[i] * scale[i & 3];
        if (!same_code(E5M2, misc[1024 + NVALUES + i], encode(E5M2, v, 0)) && wrong_vec++ < 4)
            printf("  vec4 lane %d (%a) to E5M2: 0x%02x, want 0x%02x\n", i & 3, v, misc[1024 + NVALUES + i], encode(E5M2, v, 0));
    }
    check("half to E4M3", wrong_half, NVALUES);
    check("vec4 to E5M2", wrong_vec, NVALUES);

    const float k4[4] = { 0.375f, -448.0f, 1.5f, 0.0f }, k5[4] = { -3.5f, 57344.0f, 0x1.8p-14f, 1.0f };
    int wrong_const = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t g4 = misc[1024 + 2 * NVALUES + i], g5 = misc[1028 + 2 * NVALUES + i];
        if (g4 != encode(E4M3, k4[i], 0) && wrong_const++ < 4) printf("  E4M3 constant %g: 0x%02x\n", k4[i], g4);
        if (g5 != encode(E5M2, k5[i], 0) && wrong_const++ < 4) printf("  E5M2 constant %g: 0x%02x\n", k5[i], g5);
    }
    check("FP8 constants", wrong_const, 8);
    vkDestroyPipeline(c->device, p, NULL);
}

static uint16_t to_half(float f) { _Float16 h = (_Float16)f; uint16_t u; memcpy(&u, &h, 2); return u; }
static float from_half(uint16_t u) { _Float16 h; memcpy(&h, &u, 2); return (float)h; }

static void test_matrices(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, const char *dir)
{
    float a[DIM * DIM], bm[DIM * DIM], cm[DIM * DIM], want[DIM * DIM];
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            a[i * DIM + j] = (float)((i + 2 * j) % 5 - 2);
            bm[i * DIM + j] = (float)((3 * i + j) % 7 - 3);
            cm[i * DIM + j] = (float)(i - j);
        }
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float s = cm[i * DIM + j];
            for (int k = 0; k < DIM; k++)
                s += a[i * DIM + k] * bm[k * DIM + j];
            want[i * DIM + j] = s;
        }

    struct test { const char *shader, *what; } tests[] = {
        { "float8_mm_e4m3_comp.spv", "E4M3 inputs, float accumulation" },
        { "float8_mm_e5m2_comp.spv", "E5M2 inputs, float16_t accumulation" },
        { "float8_mm_mixed_comp.spv", "E4M3 column-major times E5M2 through uint, float column-major" },
        { "float8_mm_acc_comp.spv", "E4M3 inputs and accumulator" },
    };
    for (int t = 0; t < 4; t++) {
        VkPipeline p = pipeline(c, pl, dir, tests[t].shader);
        if (!p) continue;
        struct vkbuf b[4];
        for (int i = 0; i < 4; i++) b[i] = vkctx_buffer(c, DIM * DIM * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        uint8_t *ba = b[0].map, *bb = b[1].map;
        for (int i = 0; i < DIM; i++)
            for (int j = 0; j < DIM; j++) {
                /* A column-major in the mixed test; B E5M2 there and in the E5M2 test. */
                ba[t == 2 ? j * DIM + i : i * DIM + j] = encode(t == 1 ? E5M2 : E4M3, a[i * DIM + j], 0);
                bb[i * DIM + j] = encode(t == 1 || t == 2 ? E5M2 : E4M3, bm[i * DIM + j], 0);
                if (t == 1) ((uint16_t *)b[2].map)[i * DIM + j] = to_half(cm[i * DIM + j]);
                else ((float *)b[2].map)[i * DIM + j] = cm[i * DIM + j];
            }
        memset(b[3].map, 0xee, DIM * DIM * 4);
        dispatch(c, pl, dsl, p, b, 4, 1);
        int wrong = 0, first = -1;
        float got_first = 0, want_first = 0;
        for (int i = 0; i < DIM; i++)
            for (int j = 0; j < DIM; j++) {
                float w = want[i * DIM + j], g;
                if (t == 0) g = ((float *)b[3].map)[i * DIM + j];
                else if (t == 1) g = from_half(((uint16_t *)b[3].map)[i * DIM + j]);
                else if (t == 2) g = ((float *)b[3].map)[j * DIM + i];
                else {
                    /* The constant C of 0.5 instead of cm, and the sum rounded to E4M3. */
                    float s = 0.5f;
                    for (int k = 0; k < DIM; k++) s += a[i * DIM + k] * bm[k * DIM + j];
                    w = decode(E4M3, encode(E4M3, s, 0));
                    g = decode(E4M3, ((uint8_t *)b[3].map)[i * DIM + j]);
                }
                if (g != w) { if (first < 0) { first = i * DIM + j; got_first = g; want_first = w; } wrong++; }
            }
        if (first >= 0) printf("  d[%d][%d] = %g, want %g\n", first / DIM, first % DIM, got_first, want_first);
        check(tests[t].what, wrong, DIM * DIM);
        vkDestroyPipeline(c->device, p, NULL);
    }

    VkPipeline p = pipeline(c, pl, dir, "float8_quant_comp.spv");
    if (!p) return;
    struct vkbuf b[4];
    for (int i = 0; i < 4; i++) b[i] = vkctx_buffer(c, DIM * DIM * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    float q[DIM * DIM];
    float special[] = { 0.0f, -0.0f, 1.0f, -1.0f, 464.0f, 470.0f, -1000.0f, 57344.0f, 61440.0f, 1e6f, -INFINITY, 0x1p-9f, 0x1p-10f,
                        0x1.8p-9f, 0x1p-16f, 0.3f };
    for (int i = 0; i < DIM * DIM; i++) {
        if (i < (int)(sizeof(special) / sizeof(special[0]))) q[i] = special[i];
        else { uint32_t r = next_random(); q[i] = ldexpf(1.0f + (r & 0xffff) / 65536.0f, (int)((r >> 16) % 25) - 12) * ((r >> 31) ? -1 : 1); }
    }
    memcpy(b[2].map, q, sizeof(q));
    dispatch(c, pl, dsl, p, b, 4, 1);
    const uint8_t *d = b[3].map;
    int wrong[3] = { 0 };
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float v = q[i * DIM + j];
            if (!same_code(E4M3, d[i * DIM + j], encode(E4M3, v, 0)) && wrong[0]++ < 4)
                printf("  E4M3(%a): 0x%02x\n", v, d[i * DIM + j]);
            if (!same_code(E4M3, d[64 + j * DIM + i], encode(E4M3, v, 1)) && wrong[1]++ < 4)
                printf("  saturated E4M3(%a): 0x%02x\n", v, d[64 + j * DIM + i]);
            uint8_t e5 = encode(E5M2, v, 0);
            uint8_t want5 = e5 == 0xff ? 0xff : encode(E5M2, decode(E5M2, e5) * 2.0f, 0);
            if (!same_code(E5M2, d[128 + i * DIM + j], want5) && wrong[2]++ < 4)
                printf("  E5M2(%a) * 2: 0x%02x, want 0x%02x\n", v, d[128 + i * DIM + j], want5);
        }
    check("float matrix to E4M3", wrong[0], DIM * DIM);
    check("float matrix saturated to E4M3, column-major", wrong[1], DIM * DIM);
    check("float matrix to E5M2, doubled by component", wrong[2], DIM * DIM);
    vkDestroyPipeline(c->device, p, NULL);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    struct vkctx probe;
    vkctx_init(&probe, NULL, NULL, 0);
    int float8 = has_extension(&probe, VK_EXT_SHADER_FLOAT8_EXTENSION_NAME);
    EXPECT_EQ("VK_EXT_shader_float8 is offered", float8, 1);
    if (!float8) {
        printf("FAIL (%d failures)\n", failures);
        return 1;
    }
    VkPhysicalDeviceShaderFloat8FeaturesEXT f8 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT };
    VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f8 };
    vkGetPhysicalDeviceFeatures2(probe.physical, &query);
    printf("shaderFloat8 %u, shaderFloat8CooperativeMatrix %u\n", f8.shaderFloat8, f8.shaderFloat8CooperativeMatrix);
    EXPECT_EQ("shaderFloat8", f8.shaderFloat8, 1);
    EXPECT_EQ("shaderFloat8CooperativeMatrix", f8.shaderFloat8CooperativeMatrix, 1);

    PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR getProps = (PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR)
        vkGetInstanceProcAddr(probe.instance, "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR");
    int types = 0;   /* bit 0: E4M3 x E4M3 + FP32; 1: E5M2 x E5M2 + FP16; 2: E4M3 x E5M2 + FP32; 3: E4M3 accumulator; 4: E5M2 accumulator */
    if (getProps) {
        uint32_t n = 0;
        CHECK(getProps(probe.physical, &n, NULL));
        VkCooperativeMatrixPropertiesKHR *props = calloc(n, sizeof(*props));
        for (uint32_t i = 0; i < n; i++) props[i].sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR;
        CHECK(getProps(probe.physical, &n, props));
        for (uint32_t i = 0; i < n; i++) {
            const VkCooperativeMatrixPropertiesKHR *p = &props[i];
            if (p->MSize != DIM || p->NSize != DIM || p->KSize != DIM || p->scope != VK_SCOPE_SUBGROUP_KHR || p->CType != p->ResultType)
                continue;
            if (p->AType == VK_COMPONENT_TYPE_FLOAT8_E4M3_EXT && p->BType == VK_COMPONENT_TYPE_FLOAT8_E4M3_EXT && p->CType == VK_COMPONENT_TYPE_FLOAT32_KHR) types |= 1;
            if (p->AType == VK_COMPONENT_TYPE_FLOAT8_E5M2_EXT && p->BType == VK_COMPONENT_TYPE_FLOAT8_E5M2_EXT && p->CType == VK_COMPONENT_TYPE_FLOAT16_KHR) types |= 2;
            if (p->AType == VK_COMPONENT_TYPE_FLOAT8_E4M3_EXT && p->BType == VK_COMPONENT_TYPE_FLOAT8_E5M2_EXT && p->CType == VK_COMPONENT_TYPE_FLOAT32_KHR) types |= 4;
            if (p->AType == VK_COMPONENT_TYPE_FLOAT8_E4M3_EXT && p->BType == VK_COMPONENT_TYPE_FLOAT8_E4M3_EXT && p->CType == VK_COMPONENT_TYPE_FLOAT8_E4M3_EXT) types |= 8;
            if (p->AType == VK_COMPONENT_TYPE_FLOAT8_E5M2_EXT && p->BType == VK_COMPONENT_TYPE_FLOAT8_E5M2_EXT && p->CType == VK_COMPONENT_TYPE_FLOAT8_E5M2_EXT) types |= 16;
        }
        free(props);
    }
    EXPECT_EQ("the FP8 matrix types tested are reported", types, 31);
    vkDestroyCommandPool(probe.device, probe.pool, NULL);
    vkDestroyDevice(probe.device, NULL);
    vkDestroyInstance(probe.instance, NULL);

    struct vkctx c;
    VkPhysicalDeviceShaderFloat8FeaturesEXT ef8 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT };
    ef8.shaderFloat8 = VK_TRUE;
    ef8.shaderFloat8CooperativeMatrix = VK_TRUE;
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR ecm = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR, &ef8 };
    ecm.cooperativeMatrix = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &ecm };
    f12.shaderFloat16 = VK_TRUE;
    f12.shaderInt8 = VK_TRUE;
    f12.storageBuffer8BitAccess = VK_TRUE;
    f12.vulkanMemoryModel = VK_TRUE;
    VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12 };
    f11.storageBuffer16BitAccess = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11 };
    f2.features.shaderInt16 = VK_TRUE;
    const char *exts[] = { VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME, VK_EXT_SHADER_FLOAT8_EXTENSION_NAME };
    vkctx_init(&c, &f2, exts, 2);

    VkDescriptorSetLayoutBinding b[5];
    for (int i = 0; i < 5; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 5, b };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));

    test_conversions(&c, pl, dsl, dir);
    test_matrices(&c, pl, dsl, dir);

    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
