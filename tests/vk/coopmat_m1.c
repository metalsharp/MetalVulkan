/* GPU test: VK_EXT_cooperative_matrix_maintenance1. Metal SIMD-group matrices have no reductions, transposes or
 * per-component operations of their own, so these move each invocation's two components between the invocations
 * of the SIMD-group. Checks:
 *   - the extension, its five features, and vkGetPhysicalDeviceCooperativeMatrixProperties2EXT (the KHR types for
 *     subgroup scope at the SIMD-group width or a varying size; none for another size, workgroup scope or
 *     saturating accumulation);
 *   - on float matrices (coopmat_m1_float.comp): row, column and whole-matrix reductions (one in a function of its
 *     own), a per-element operation with another matrix, a constant and a function reading a buffer, accumulators
 *     converted to A and B and multiplied, a transpose multiplied, a transpose to float16_t, an A matrix converted
 *     to an accumulator, and coordinates queried where some invocations are inactive, in a function;
 *   - on float16_t, bfloat16_t and E4M3 matrices (coopmat_m1_types.comp): reductions, transposes and per-element
 *     operations in each type, and an E4M3 transpose converted to float and multiplied.
 *   coopmat_m1 <dir with coopmat_m1_*_comp.spv> */
#include "vkcommon.h"
#include <math.h>

#ifndef VK_EXT_cooperative_matrix_maintenance1
#define VK_EXT_COOPERATIVE_MATRIX_MAINTENANCE_1_EXTENSION_NAME "VK_EXT_cooperative_matrix_maintenance1"
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_MAINTENANCE_1_FEATURES_EXT ((VkStructureType)1000659000)
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_INFO_2_EXT ((VkStructureType)1000659001)
#define VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_2_EXT ((VkStructureType)1000659002)
#define VK_COOPERATIVE_MATRIX_SATURATING_ACCUMULATION_BIT_EXT 0x00000001
typedef struct VkCooperativeMatrixProperties2EXT {
    VkStructureType sType; void *pNext;
    uint32_t MGranularity, NGranularity, KGranularity;
    VkComponentTypeKHR AType, BType, CType, ResultType;
} VkCooperativeMatrixProperties2EXT;
typedef struct VkPhysicalDeviceCooperativeMatrixInfo2EXT {
    VkStructureType sType; const void *pNext;
    VkScopeKHR scope; uint32_t invocations, subgroupSize; VkFlags flags;
} VkPhysicalDeviceCooperativeMatrixInfo2EXT;
typedef struct VkPhysicalDeviceCooperativeMatrixMaintenance1FeaturesEXT {
    VkStructureType sType; void *pNext;
    VkBool32 cooperativeMatrixProperties2, cooperativeMatrixReductions, cooperativeMatrixConversions,
             cooperativeMatrixPerElementOperations, cooperativeMatrixGetCoordinate;
} VkPhysicalDeviceCooperativeMatrixMaintenance1FeaturesEXT;
typedef VkResult (VKAPI_PTR *PFN_vkGetPhysicalDeviceCooperativeMatrixProperties2EXT)(VkPhysicalDevice,
    const VkPhysicalDeviceCooperativeMatrixInfo2EXT *, uint32_t *, VkCooperativeMatrixProperties2EXT *);
#endif

#define DIM 8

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

/* Runs a shader once, in one SIMD-group, on bufs[0..4). */
static void dispatch(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, VkPipeline p, struct vkbuf *bufs)
{
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c->device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
    VkDescriptorSet ds;
    CHECK(vkAllocateDescriptorSets(c->device, &dai, &ds));
    VkDescriptorBufferInfo bi[4];
    for (uint32_t i = 0; i < 4; i++)
        bi[i] = (VkDescriptorBufferInfo){ bufs[i].buffer, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, ds, 0, 0, 4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, bi };
    vkUpdateDescriptorSets(c->device, 1, &w, 0, NULL);
    VkCommandBuffer cb = vkctx_begin(c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdDispatch(cb, 1, 1, 1);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkctx_submit(c, cb);
    vkDestroyDescriptorPool(c->device, dp, NULL);
}

/* Compares an 8x8 result with what it should be, printing the first difference. */
static void check(const char *what, const float *got, const float *want)
{
    int wrong = 0, first = -1;
    for (int i = 0; i < DIM * DIM; i++)
        if (got[i] != want[i] && wrong++ == 0)
            first = i;
    if (first >= 0)
        printf("  [%d][%d] = %g, want %g\n", first / DIM, first % DIM, got[first], want[first]);
    printf("%s: %d of %d wrong\n", what, wrong, DIM * DIM);
    EXPECT_EQ(what, wrong, 0);
}

static uint16_t to_half(float f) { _Float16 h = (_Float16)f; uint16_t u; memcpy(&u, &h, 2); return u; }
static float from_half(uint16_t u) { _Float16 h; memcpy(&h, &u, 2); return (float)h; }
static uint16_t to_bf16(float f) { uint32_t u; memcpy(&u, &f, 4); return (uint16_t)(u >> 16); }   /* exact values only */
static float from_bf16(uint16_t b) { uint32_t u = (uint32_t)b << 16; float f; memcpy(&f, &u, 4); return f; }

/* E4M3 (OCP 8-bit floating point): finite values only, rounded to nearest even by search. */
static float from_e4m3(uint8_t c)
{
    int e = (c >> 3) & 15, m = c & 7;
    float v = e ? ldexpf(1.0f + m / 8.0f, e - 7) : ldexpf((float)m, -9);
    return (c & 0x80) ? -v : v;
}
static uint8_t to_e4m3(float x)
{
    int best = 0;
    for (int c = 1; c <= 0x7e; c++) {
        float d = fabsf(fabsf(x) - from_e4m3((uint8_t)c)), db = fabsf(fabsf(x) - from_e4m3((uint8_t)best));
        if (d < db || (d == db && !(c & 1))) best = c;
    }
    return (uint8_t)(best | (signbit(x) ? 0x80 : 0));
}

static void test_float(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, const char *dir)
{
    VkPipeline p = pipeline(c, pl, dir, "coopmat_m1_float_comp.spv");
    if (!p) return;
    float m[DIM][DIM], n[DIM][DIM];
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            m[i][j] = (float)((i * 3 + j * 5) % 11 - 5);
            n[i][j] = (float)((i * 7 + j * 2) % 9 - 4);
        }
    struct vkbuf b[4] = {
        vkctx_buffer(c, 2 * DIM * DIM * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, 8 * DIM * DIM * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, DIM * DIM * 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
        vkctx_buffer(c, 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT),
    };
    memcpy(b[0].map, m, sizeof(m));
    memcpy((float *)b[0].map + DIM * DIM, n, sizeof(n));
    memset(b[1].map, 0xee, 8 * DIM * DIM * 4);
    *(float *)b[3].map = 0.5f;
    dispatch(c, pl, dsl, p, b);
    const float *o = b[1].map;

    float want[DIM * DIM], got16[DIM * DIM];
    float total = 0;
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++)
            total += m[i][j];
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float mx = -INFINITY;
            for (int k = 0; k < DIM; k++) mx = fmaxf(mx, m[i][k]);
            want[i * DIM + j] = mx;
        }
    check("row reduction (max, in a function)", o, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float s = 0;
            for (int k = 0; k < DIM; k++) s += m[k][j];
            want[i * DIM + j] = s;
        }
    check("column reduction (sum)", o + 64, want);
    for (int i = 0; i < DIM * DIM; i++) want[i] = total;
    check("row and column reduction (sum)", o + 128, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++)
            want[i * DIM + j] = m[i][j] * 3.0f + (float)(i * 10 + j) + n[i][j] * 0.5f;
    check("per-element operation", o + 192, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float s = 0;
            for (int k = 0; k < DIM; k++) s += m[i][k] * n[k][j];
            want[i * DIM + j] = s;
        }
    check("accumulators converted to A and B, multiplied", o + 256, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float t = 0;
            for (int k = 0; k < DIM; k++) t += n[i][k] * m[j][k];
            want[i * DIM + j] = t;
        }
    check("transpose to B, multiplied", o + 320, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            want[i * DIM + j] = n[j][i];
            got16[i * DIM + j] = from_half(((uint16_t *)b[2].map)[i * DIM + j]);
        }
    check("transpose to float16_t", got16, want);
    check("A converted to an accumulator", o + 384, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++)
            want[i * DIM + j] = m[i][j] > 0 ? (float)(i * DIM + j) : -1.0f;
    check("coordinates, some invocations inactive", o + 448, want);
    vkDestroyPipeline(c->device, p, NULL);
}

static void test_types(struct vkctx *c, VkPipelineLayout pl, VkDescriptorSetLayout dsl, const char *dir)
{
    VkPipeline p = pipeline(c, pl, dir, "coopmat_m1_types_comp.spv");
    if (!p) return;
    struct vkbuf b[4];
    for (int i = 0; i < 4; i++) b[i] = vkctx_buffer(c, 4 * DIM * DIM * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    float mh[DIM][DIM], mb[DIM][DIM], me[DIM][DIM];
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            mh[i][j] = (float)((i + 2 * j) % 7 - 3);
            mb[i][j] = (float)((3 * i + j) % 13 - 6);
            me[i][j] = (float)((i * 5 + j * 3) % 9 - 4) * 0.5f;
            ((uint16_t *)b[0].map)[i * DIM + j] = to_half(mh[i][j]);
            ((uint16_t *)b[1].map)[i * DIM + j] = to_bf16(mb[i][j]);
            ((uint8_t *)b[2].map)[i * DIM + j] = to_e4m3(me[i][j]);
        }
    dispatch(c, pl, dsl, p, b);
    const uint16_t *h = b[0].map, *bf = b[1].map;
    const uint8_t *e = b[2].map;

    float got[DIM * DIM], want[DIM * DIM];
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float s = 0;
            for (int k = 0; k < DIM; k++) s += mh[i][k];
            want[i * DIM + j] = s;
            got[i * DIM + j] = from_half(h[64 + i * DIM + j]);
        }
    check("float16_t row reduction (sum)", got, want);

    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            float mx = -INFINITY;
            for (int k = 0; k < DIM; k++) mx = fmaxf(mx, mb[k][j]);
            want[i * DIM + j] = mx;
            got[i * DIM + j] = from_bf16(bf[64 + i * DIM + j]);
        }
    check("bfloat16_t column reduction (max)", got, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            want[i * DIM + j] = mb[j][i];
            got[i * DIM + j] = from_bf16(bf[128 + i * DIM + j]);
        }
    check("bfloat16_t transpose", got, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            want[i * DIM + j] = -mb[i][j];
            got[i * DIM + j] = from_bf16(bf[192 + i * DIM + j]);
        }
    check("bfloat16_t per-element operation", got, want);

    float mx = -INFINITY;
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++)
            mx = fmaxf(mx, me[i][j]);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            want[i * DIM + j] = mx;
            got[i * DIM + j] = from_e4m3(e[64 + i * DIM + j]);
        }
    check("E4M3 row and column reduction (max)", got, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            want[i * DIM + j] = me[j][i];
            got[i * DIM + j] = from_e4m3(e[128 + i * DIM + j]);
        }
    check("E4M3 transpose", got, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++) {
            want[i * DIM + j] = from_e4m3(to_e4m3(me[i][j] * (float)i));
            got[i * DIM + j] = from_e4m3(e[192 + i * DIM + j]);
        }
    check("E4M3 per-element operation", got, want);
    for (int i = 0; i < DIM; i++)
        for (int j = 0; j < DIM; j++)
            want[i * DIM + j] = 2.0f * me[j][i];
    check("E4M3 transposed to float, multiplied", (const float *)b[3].map, want);
    vkDestroyPipeline(c->device, p, NULL);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    struct vkctx probe;
    vkctx_init(&probe, NULL, NULL, 0);
    int m1 = has_extension(&probe, VK_EXT_COOPERATIVE_MATRIX_MAINTENANCE_1_EXTENSION_NAME);
    EXPECT_EQ("VK_EXT_cooperative_matrix_maintenance1 is offered", m1, 1);
    if (!m1) {
        printf("FAIL (%d failures)\n", failures);
        return 1;
    }
    VkPhysicalDeviceCooperativeMatrixMaintenance1FeaturesEXT f1 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_MAINTENANCE_1_FEATURES_EXT };
    VkPhysicalDeviceFeatures2 query = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f1 };
    vkGetPhysicalDeviceFeatures2(probe.physical, &query);
    printf("properties2 %u, reductions %u, conversions %u, per-element operations %u, get coordinate %u\n",
           f1.cooperativeMatrixProperties2, f1.cooperativeMatrixReductions, f1.cooperativeMatrixConversions,
           f1.cooperativeMatrixPerElementOperations, f1.cooperativeMatrixGetCoordinate);
    EXPECT_EQ("all five features", f1.cooperativeMatrixProperties2 + f1.cooperativeMatrixReductions +
              f1.cooperativeMatrixConversions + f1.cooperativeMatrixPerElementOperations + f1.cooperativeMatrixGetCoordinate, 5);

    /* The KHR query's types, the same through the new query. */
    PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR getProps = (PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR)
        vkGetInstanceProcAddr(probe.instance, "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR");
    PFN_vkGetPhysicalDeviceCooperativeMatrixProperties2EXT getProps2 = (PFN_vkGetPhysicalDeviceCooperativeMatrixProperties2EXT)
        vkGetInstanceProcAddr(probe.instance, "vkGetPhysicalDeviceCooperativeMatrixProperties2EXT");
    EXPECT_EQ("vkGetPhysicalDeviceCooperativeMatrixProperties2EXT is found", getProps2 != NULL, 1);
    if (getProps && getProps2) {
        uint32_t n = 0;
        CHECK(getProps(probe.physical, &n, NULL));
        VkCooperativeMatrixPropertiesKHR *props = calloc(n, sizeof(*props));
        for (uint32_t i = 0; i < n; i++) props[i].sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR;
        CHECK(getProps(probe.physical, &n, props));

        VkPhysicalDeviceSubgroupProperties sg = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES };
        VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &sg };
        vkGetPhysicalDeviceProperties2(probe.physical, &p2);
        struct { VkScopeKHR scope; uint32_t subgroup, flags, want; const char *what; } queries[] = {
            { VK_SCOPE_SUBGROUP_KHR, sg.subgroupSize, 0, n, "properties2 at the subgroup size" },
            { VK_SCOPE_SUBGROUP_KHR, 0, 0, n, "properties2 for a varying subgroup size" },
            { VK_SCOPE_SUBGROUP_KHR, sg.subgroupSize / 2, 0, 0, "properties2 at half the subgroup size" },
            { VK_SCOPE_WORKGROUP_KHR, sg.subgroupSize, 0, 0, "properties2 in workgroup scope" },
            { VK_SCOPE_SUBGROUP_KHR, sg.subgroupSize, VK_COOPERATIVE_MATRIX_SATURATING_ACCUMULATION_BIT_EXT, 0,
              "properties2 with saturating accumulation" },
        };
        for (unsigned q = 0; q < sizeof(queries) / sizeof(queries[0]); q++) {
            VkPhysicalDeviceCooperativeMatrixInfo2EXT info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_INFO_2_EXT, NULL,
                queries[q].scope, 64, queries[q].subgroup, queries[q].flags };
            uint32_t n2 = 0;
            CHECK(getProps2(probe.physical, &info, &n2, NULL));
            EXPECT_EQ(queries[q].what, n2, queries[q].want);
            if (!n2) continue;
            VkCooperativeMatrixProperties2EXT *props2 = calloc(n2, sizeof(*props2));
            for (uint32_t i = 0; i < n2; i++) props2[i].sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_2_EXT;
            uint32_t partial = n2 - 1;
            EXPECT_EQ("properties2 into too few", getProps2(probe.physical, &info, &partial, props2), VK_INCOMPLETE);
            CHECK(getProps2(probe.physical, &info, &n2, props2));
            int same = 0;
            for (uint32_t i = 0; i < n2 && i < n; i++)
                same += props2[i].MGranularity == props[i].MSize && props2[i].NGranularity == props[i].NSize &&
                        props2[i].KGranularity == props[i].KSize && props2[i].AType == props[i].AType &&
                        props2[i].BType == props[i].BType && props2[i].CType == props[i].CType &&
                        props2[i].ResultType == props[i].ResultType;
            EXPECT_EQ("properties2 are the KHR properties", same, (int)n);
            free(props2);
        }
        free(props);
    }
    vkDestroyCommandPool(probe.device, probe.pool, NULL);
    vkDestroyDevice(probe.device, NULL);
    vkDestroyInstance(probe.instance, NULL);

    struct vkctx c;
    VkPhysicalDeviceCooperativeMatrixMaintenance1FeaturesEXT e1 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_MAINTENANCE_1_FEATURES_EXT };
    e1.cooperativeMatrixProperties2 = e1.cooperativeMatrixReductions = e1.cooperativeMatrixConversions =
        e1.cooperativeMatrixPerElementOperations = e1.cooperativeMatrixGetCoordinate = VK_TRUE;
    VkPhysicalDeviceShaderFloat8FeaturesEXT ef8 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT8_FEATURES_EXT, &e1 };
    ef8.shaderFloat8 = ef8.shaderFloat8CooperativeMatrix = VK_TRUE;
    VkPhysicalDeviceShaderBfloat16FeaturesKHR ebf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_BFLOAT16_FEATURES_KHR, &ef8 };
    ebf.shaderBFloat16Type = ebf.shaderBFloat16CooperativeMatrix = VK_TRUE;
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR ecm = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR, &ebf };
    ecm.cooperativeMatrix = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &ecm };
    f12.shaderFloat16 = f12.shaderInt8 = f12.storageBuffer8BitAccess = f12.vulkanMemoryModel = VK_TRUE;
    VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12 };
    f11.storageBuffer16BitAccess = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11 };
    f2.features.shaderInt16 = VK_TRUE;
    const char *exts[] = { VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME, VK_KHR_SHADER_BFLOAT16_EXTENSION_NAME,
                           VK_EXT_SHADER_FLOAT8_EXTENSION_NAME, VK_EXT_COOPERATIVE_MATRIX_MAINTENANCE_1_EXTENSION_NAME };
    vkctx_init(&c, &f2, exts, 4);

    VkDescriptorSetLayoutBinding b[4];
    for (int i = 0; i < 4; i++)
        b[i] = (VkDescriptorSetLayoutBinding){ i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 4, b };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dsl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));

    test_float(&c, pl, dsl, dir);
    test_types(&c, pl, dsl, dir);

    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
