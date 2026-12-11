/* GPU test: VK_EXT_cooperative_vector. Its API is VK_NV_cooperative_vector's under new names, with a feature
 * structure of its own; its SPIR-V loads abstract matrices, multiplies ordinary vectors by them and accumulates outer
 * products. Checks:
 *   - the extension, its features (no robust buffer access) and its three commands under their EXT names, with
 *     vkConvertCooperativeVectorMatrixEXT converting a matrix from row-major to column-major;
 *   - coopvec_ext.spvasm: float32 matrices loaded row-major and column-major and picked by OpSelect, multiplied with
 *     and without a bias; an optimal, transposed int8 matrix multiplied by packed int8s plus a bias that the operands
 *     make unsigned and that clamps to the signed result; and an unsigned input that the operands make signed,
 *     clamping to int8 before it's multiplied;
 *   - coopvec_ext_training.spvasm: four workgroups' outer products of float16 vectors accumulated into float32 and
 *     float16 matrices.
 *   coopvec_ext <dir with coopvec_ext_spvasm.spv and coopvec_ext_training_spvasm.spv>
 * The shaders need a spirv-as that knows SPV_EXT_cooperative_vector; without them, the test checks only the API. */
#include "vkcommon.h"
#include <math.h>

#ifndef VK_EXT_cooperative_vector
#define VK_EXT_COOPERATIVE_VECTOR_EXTENSION_NAME "VK_EXT_cooperative_vector"
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_VECTOR_FEATURES_EXT ((VkStructureType)1000699000)
typedef struct VkPhysicalDeviceCooperativeVectorFeaturesEXT {
    VkStructureType sType; void *pNext;
    VkBool32 cooperativeVector, cooperativeVectorTraining, cooperativeVectorRobustBufferAccess;
} VkPhysicalDeviceCooperativeVectorFeaturesEXT;
#endif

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

static VkShaderModule load_shader(struct vkctx *c, const char *dir, const char *name)
{
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f)
        return VK_NULL_HANDLE;
    fclose(f);
    return vkctx_shader(c, path);
}

/* A compute pipeline over four storage buffers. */
struct pipe { VkDescriptorSetLayout sl; VkPipelineLayout pl; VkPipeline pipeline; VkDescriptorSet set; };
static struct pipe make_pipe(struct vkctx *c, VkShaderModule shader, struct vkbuf *bufs, uint32_t count)
{
    struct pipe p;
    VkDescriptorSetLayoutBinding bind[4];
    VkDescriptorBufferInfo bi[4];
    for (uint32_t i = 0; i < count; i++) {
        bind[i] = (VkDescriptorSetLayoutBinding){ i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL };
        bi[i] = (VkDescriptorBufferInfo){ bufs[i].buffer, 0, VK_WHOLE_SIZE };
    }
    VkDescriptorSetLayoutCreateInfo sli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, count, bind };
    CHECK(vkCreateDescriptorSetLayout(c->device, &sli, NULL, &p.sl));
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &p.sl, 0, NULL };
    CHECK(vkCreatePipelineLayout(c->device, &pli, NULL, &p.pl));
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, shader, "main", NULL }, p.pl, VK_NULL_HANDLE, 0 };
    CHECK(vkCreateComputePipelines(c->device, VK_NULL_HANDLE, 1, &cpi, NULL, &p.pipeline));
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 1, &ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c->device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &p.sl };
    CHECK(vkAllocateDescriptorSets(c->device, &dai, &p.set));
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, p.set, 0, 0, count, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, bi, NULL };
    vkUpdateDescriptorSets(c->device, 1, &w, 0, NULL);
    return p;
}

static void run(struct vkctx *c, struct pipe *p, uint32_t groups)
{
    VkCommandBuffer cb = vkctx_begin(c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pipeline);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p->pl, 0, 1, &p->set, 0, NULL);
    vkCmdDispatch(cb, groups, 1, 1);
    vkctx_submit(c, cb);
}

static int near(float got, float want) { return fabsf(got - want) <= 1e-3f * fmaxf(1.0f, fabsf(want)); }
static float half_to_float(uint16_t h) { _Float16 f; memcpy(&f, &h, 2); return (float)f; }
static int32_t clamp_i8(int64_t v) { return v < -128 ? -128 : v > 127 ? 127 : (int32_t)v; }

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    struct vkctx probe;
    vkctx_init(&probe, NULL, NULL, 0);
    if (!has_extension(&probe, VK_EXT_COOPERATIVE_VECTOR_EXTENSION_NAME)) {
        printf("FAIL: no %s\n", VK_EXT_COOPERATIVE_VECTOR_EXTENSION_NAME);
        return 1;
    }
    VkPhysicalDeviceCooperativeVectorFeaturesEXT cvf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_VECTOR_FEATURES_EXT };
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &cvf };
    vkGetPhysicalDeviceFeatures2(probe.physical, &f2);
    EXPECT_EQ("cooperativeVector", cvf.cooperativeVector, 1);
    EXPECT_EQ("cooperativeVectorTraining", cvf.cooperativeVectorTraining, 1);
    EXPECT_EQ("cooperativeVectorRobustBufferAccess", cvf.cooperativeVectorRobustBufferAccess, 0);

    /* The device, with the shaders' 8- and 16-bit types. */
    VkPhysicalDeviceVulkan11Features v11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
    v11.storageBuffer16BitAccess = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v11 };
    v12.shaderInt8 = VK_TRUE;
    v12.shaderFloat16 = VK_TRUE;
    v12.storageBuffer8BitAccess = VK_TRUE;
    VkPhysicalDeviceCooperativeVectorFeaturesEXT enable = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_VECTOR_FEATURES_EXT, &v12, VK_TRUE, VK_TRUE, VK_FALSE };
    const char *ext = VK_EXT_COOPERATIVE_VECTOR_EXTENSION_NAME;
    struct vkctx c;
    vkctx_init(&c, &enable, &ext, 1);

    /* The commands under their EXT names. */
    PFN_vkGetPhysicalDeviceCooperativeVectorPropertiesNV getProps =
        (PFN_vkGetPhysicalDeviceCooperativeVectorPropertiesNV)vkGetInstanceProcAddr(c.instance, "vkGetPhysicalDeviceCooperativeVectorPropertiesEXT");
    PFN_vkConvertCooperativeVectorMatrixNV convert =
        (PFN_vkConvertCooperativeVectorMatrixNV)vkGetDeviceProcAddr(c.device, "vkConvertCooperativeVectorMatrixEXT");
    EXPECT_EQ("vkGetPhysicalDeviceCooperativeVectorPropertiesEXT", getProps != NULL, 1);
    EXPECT_EQ("vkConvertCooperativeVectorMatrixEXT", convert != NULL, 1);
    EXPECT_EQ("vkCmdConvertCooperativeVectorMatrixEXT", vkGetDeviceProcAddr(c.device, "vkCmdConvertCooperativeVectorMatrixEXT") != NULL, 1);
    if (getProps) {
        uint32_t n = 0;
        CHECK(getProps(c.physical, &n, NULL));
        EXPECT_EQ("cooperative vector property count", n > 0, 1);
    }
    if (convert) {
        float src[6] = { 1, 2, 3, 4, 5, 6 }, dst[6] = { 0 }; /* 2x3 row-major to column-major */
        size_t size = sizeof(dst);
        VkConvertCooperativeVectorMatrixInfoNV ci = { VK_STRUCTURE_TYPE_CONVERT_COOPERATIVE_VECTOR_MATRIX_INFO_NV };
        ci.srcSize = sizeof(src);
        ci.srcData.hostAddress = src;
        ci.pDstSize = &size;
        ci.dstData.hostAddress = dst;
        ci.srcComponentType = ci.dstComponentType = VK_COMPONENT_TYPE_FLOAT32_KHR;
        ci.numRows = 2;
        ci.numColumns = 3;
        ci.srcLayout = VK_COOPERATIVE_VECTOR_MATRIX_LAYOUT_ROW_MAJOR_NV;
        ci.srcStride = 12;
        ci.dstLayout = VK_COOPERATIVE_VECTOR_MATRIX_LAYOUT_COLUMN_MAJOR_NV;
        ci.dstStride = 8;
        CHECK(convert(c.device, &ci));
        float want[6] = { 1, 4, 2, 5, 3, 6 };
        for (int i = 0; i < 6; i++)
            EXPECT_EQ("converted matrix component", (int)dst[i], (int)want[i]);
    }

    VkShaderModule inference = load_shader(&c, dir, "coopvec_ext_spvasm.spv");
    VkShaderModule training = load_shader(&c, dir, "coopvec_ext_training_spvasm.spv");
    if (!inference || !training) {
        printf(failures ? "FAIL (%d failures)\n" : "PASS (%d failures; API only: the shaders didn't assemble)\n", failures);
        return failures != 0;
    }

    /* Multiplies. */
    VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    struct vkbuf bufs[4] = { vkctx_buffer(&c, 64 * 4, usage), vkctx_buffer(&c, 64, usage), vkctx_buffer(&c, 8 * 16, usage),
                             vkctx_buffer(&c, 8 * 16, usage) };
    float *mat = bufs[0].map, *io = bufs[2].map;
    int8_t *imat = bufs[1].map;
    uint32_t *iio = bufs[3].map;
    memset(bufs[2].map, 0, 8 * 16);
    memset(bufs[3].map, 0, 8 * 16);
    for (int i = 0; i < 64; i++)
        mat[i] = (float)((i * 7) % 11) - 5.0f;
    for (int i = 0; i < 64; i++)
        imat[i] = (int8_t)((i * 37) % 255 - 127);
    float in[4] = { 1.5f, -2.0f, 0.25f, 3.0f }, bias[4] = { 10, -20, 30, -40 };
    memcpy(io, in, 16);
    memcpy(io + 4, bias, 16);
    uint32_t in8[4] = { 5, 0xfffffffeu, 300, 0x80000000u }, ibias[4] = { 0xffffffffu, 7, 100, 0x7fffffffu };
    memcpy(iio, in8, 16);
    memcpy(iio + 8, ibias, 16);
    struct pipe p = make_pipe(&c, inference, bufs, 4);
    run(&c, &p, 1);
    for (int x = 0; x < 2; x++) {
        for (int o = 0; o < 4; o++) {
            float sum = 0;
            for (int k = 0; k < 4; k++)
                sum += in[k] * (x ? mat[8 + k * 4 + o] : mat[o * 4 + k]);
            float want = 2 * sum + bias[o], got = io[(2 + x) * 4 + o];
            if (!near(got, want)) {
                printf("float invocation %d component %d: got %g, want %g\n", x, o, got, want);
                failures++;
            }
        }
    }
    /* The packed input's first eight int8s are 0, 0, 0, 0, 1, 0, 0, 0; the bias is unsigned and clamps to int32. */
    for (int o = 0; o < 4; o++) {
        int64_t b = ibias[o] > 0x7fffffffu ? 0x7fffffff : ibias[o];
        int64_t packed = imat[4 * 4 + o] + b;
        int64_t plain = 0;
        for (int k = 0; k < 4; k++)
            plain += (int64_t)imat[o * 4 + k] * clamp_i8((int32_t)in8[k]);
        uint32_t want = (uint32_t)(packed + plain);
        EXPECT_EQ("int8 result", iio[3 * 4 + o], want);
    }

    /* Training: four workgroups accumulate the same outer product. */
    struct vkbuf tbufs[3] = { vkctx_buffer(&c, 8 * 16, usage), vkctx_buffer(&c, 8 * 4, usage), vkctx_buffer(&c, 16 * 2, usage) };
    float a[4] = { 0.5f, -1.0f, 2.0f, 0.25f }, b2[4] = { 3.0f, -0.5f, 0, 0 };
    memcpy(tbufs[0].map, a, 16);
    memcpy((float *)tbufs[0].map + 4, b2, 16);
    memset(tbufs[1].map, 0, 8 * 4);
    memset(tbufs[2].map, 0, 16 * 2);
    struct pipe t = make_pipe(&c, training, tbufs, 3);
    run(&c, &t, 4);
    float *acc = tbufs[1].map;
    uint16_t *hacc = tbufs[2].map;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 2; j++) {
            float want = 4 * a[i] * b2[j];
            if (!near(acc[i * 2 + j], want) || !near(half_to_float(hacc[8 + i * 2 + j]), want)) {
                printf("outer product (%d, %d): got %g and %g, want %g\n", i, j, acc[i * 2 + j], half_to_float(hacc[8 + i * 2 + j]), want);
                failures++;
            }
        }

    printf(failures ? "FAIL (%d failures)\n" : "PASS (%d failures)\n", failures);
    return failures != 0;
}
