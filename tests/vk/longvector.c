/* GPU test: VK_EXT_shader_long_vector. The feature and maxVectorComponents; then longvector.comp, whose vectors of 1, 5,
 * 6, 8 and 9 components are in a std430 buffer (padded arrays), a scalar one, a std140 uniform buffer (padded array),
 * push constants, shared memory and a function's in and inout parameters. It checks arithmetic, min/max/clamp/fma,
 * dynamic indexing and insertion, dot/length/normalize, comparisons with any/all and mix, bitcasts, conversions, 8- and
 * 16-bit components, bitCount/findLSB and construction from components. */
#include "vkcommon.h"
#include <math.h>

/* In430 (std430) */
#define IN_X 0
#define IN_P 256
#define IN_IV 320
#define IN_BYTES 340
#define IN_H 352
#define IN_SIZE 368
/* Out (scalar) */
#define OUT_Y 0
#define OUT_Q 256
#define OUT_F 296
#define OUT_U 424
#define OUT_SIZE 552

static void expect_float(const char *what, float got, float want, float tolerance)
{
    if (!(fabsf(got - want) <= tolerance))
    {
        printf("  %s: got %g, want %g\n", what, got, want);
        failures++;
    }
}

static uint16_t to_half(float f)
{
    __fp16 h = (__fp16)f;
    uint16_t bits;
    memcpy(&bits, &h, 2);
    return bits;
}

int main(int argc, char **argv)
{
    struct vkctx c;
    VkPhysicalDeviceShaderLongVectorFeaturesEXT lvf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_LONG_VECTOR_FEATURES_EXT };
    lvf.longVector = VK_TRUE;
    VkPhysicalDeviceVulkan11Features f11 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &lvf };
    f11.storageBuffer16BitAccess = VK_TRUE;
    f11.uniformAndStorageBuffer16BitAccess = VK_TRUE;
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &f11 };
    f12.shaderInt8 = VK_TRUE;
    f12.shaderFloat16 = VK_TRUE;
    f12.storageBuffer8BitAccess = VK_TRUE;
    f12.uniformAndStorageBuffer8BitAccess = VK_TRUE;
    f12.scalarBlockLayout = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12 };
    f2.features.shaderInt16 = VK_TRUE;
    const char *extensions[] = { VK_EXT_SHADER_LONG_VECTOR_EXTENSION_NAME };
    vkctx_init(&c, &f2, extensions, 1);

    VkPhysicalDeviceShaderLongVectorFeaturesEXT qf = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_LONG_VECTOR_FEATURES_EXT };
    VkPhysicalDeviceFeatures2 q2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &qf };
    vkGetPhysicalDeviceFeatures2(c.physical, &q2);
    EXPECT_EQ("longVector", qf.longVector, 1);
    VkPhysicalDeviceShaderLongVectorPropertiesEXT lvp = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_LONG_VECTOR_PROPERTIES_EXT };
    VkPhysicalDeviceProperties2 p2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &lvp };
    vkGetPhysicalDeviceProperties2(c.physical, &p2);
    EXPECT_EQ("maxVectorComponents", lvp.maxVectorComponents, 1024);

    VkDescriptorSetLayoutBinding b[3] = {
        { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
        { 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
    };
    VkDescriptorSetLayoutCreateInfo dli = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, NULL, 0, 3, b };
    VkDescriptorSetLayout dsl;
    CHECK(vkCreateDescriptorSetLayout(c.device, &dli, NULL, &dsl));
    VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 24 };
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, NULL, 0, 1, &dsl, 1, &pcr };
    VkPipelineLayout pl;
    CHECK(vkCreatePipelineLayout(c.device, &pli, NULL, &pl));
    VkShaderModule cs = vkctx_shader(&c, argv[1]);
    VkComputePipelineCreateInfo cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, NULL, 0,
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, NULL, 0, VK_SHADER_STAGE_COMPUTE_BIT, cs, "main", NULL }, pl };
    VkPipeline p;
    CHECK(vkCreateComputePipelines(c.device, VK_NULL_HANDLE, 1, &cpi, NULL, &p));

    /* Inputs. Padding is filled with a marker that must survive. */
    struct vkbuf in = vkctx_buffer(&c, IN_SIZE, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    struct vkbuf out = vkctx_buffer(&c, OUT_SIZE, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    struct vkbuf ubuf = vkctx_buffer(&c, 96, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    uint8_t *ib = in.map;
    memset(ib, 0xAB, IN_SIZE);
    memset(out.map, 0, OUT_SIZE);
    float x[8][8];
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 8; k++)
        {
            x[i][k] = (float)(i * 8 + k + 1);
            memcpy(ib + IN_X + i * 32 + k * 4, &x[i][k], 4);
        }
    const float pin[2][5] = { { 0, 0, 0, 0, 0 }, { 1.5f, -2.0f, 3.0f, 0.25f, 10.0f } };
    for (int e = 0; e < 2; e++)
        memcpy(ib + IN_P + e * 32, pin[e], 20);
    const int32_t iv[5] = { -7, 3, 10, -2, 5 };
    memcpy(ib + IN_IV, iv, 20);
    for (int j = 0; j < 9; j++)
        ib[IN_BYTES + j] = (uint8_t)j;
    const float hin[6] = { 1.0f, 1.5f, -2.0f, 0.25f, 100.0f, 3.0f };
    for (int j = 0; j < 6; j++)
    {
        uint16_t hb = to_half(hin[j]);
        memcpy(ib + IN_H + j * 2, &hb, 2);
    }
    const int32_t ua[2][5] = { { 1, 2, 3, 4, 5 }, { 0, 5, 5, 0, 6 } };
    const float uc[6] = { 1.5f, 2.0f, 3.0f, 4.0f, 5.0f, 6.25f };
    memset(ubuf.map, 0, 96);
    for (int e = 0; e < 2; e++)
        memcpy((uint8_t *)ubuf.map + e * 32, ua[e], 20);
    memcpy((uint8_t *)ubuf.map + 64, uc, 24);
    struct { uint32_t k[5]; float s; } push = { { 1, 2, 12, 0x80, 7 }, 0.5f };

    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 }, { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 } };
    VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, NULL, 0, 1, 2, ps };
    VkDescriptorPool dp;
    CHECK(vkCreateDescriptorPool(c.device, &dpi, NULL, &dp));
    VkDescriptorSetAllocateInfo dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, dp, 1, &dsl };
    VkDescriptorSet ds;
    CHECK(vkAllocateDescriptorSets(c.device, &dai, &ds));
    VkDescriptorBufferInfo bi[3] = { { in.buffer, 0, VK_WHOLE_SIZE }, { out.buffer, 0, VK_WHOLE_SIZE }, { ubuf.buffer, 0, VK_WHOLE_SIZE } };
    VkWriteDescriptorSet w[3];
    for (int j = 0; j < 3; j++)
    {
        VkWriteDescriptorSet wj = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, ds, (uint32_t)j, 0, 1, b[j].descriptorType, NULL, &bi[j] };
        w[j] = wj;
    }
    vkUpdateDescriptorSets(c.device, 3, w, 0, NULL);
    VkCommandBuffer cb = vkctx_begin(&c);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);
    vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cb, 1, 1, 1);
    vkctx_submit(&c, cb);

    const uint8_t *ob = out.map;
    float f[32];
    uint32_t u[32];
    memcpy(f, ob + OUT_F, sizeof(f));
    memcpy(u, ob + OUT_U, sizeof(u));
    char name[96];

    /* y[i]: each invocation's vector and its neighbour's, from shared memory. */
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 8; k++)
        {
            float xv = x[i][k], nv = x[(i + 1) % 8][k] * push.s;
            float want = fmaxf(xv, nv) - fminf(xv, nv) + fminf(fmaxf(xv, 2.0f), 5.0f) + (xv * nv + 1.0f);
            if (k == i)
                want = -1.0f;
            float got;
            memcpy(&got, ob + OUT_Y + i * 32 + k * 4, 4);
            snprintf(name, sizeof(name), "y[%d][%d]", i, k);
            expect_float(name, got, want, 0);
        }

    float dot01 = 0;
    for (int k = 0; k < 8; k++)
        dot01 += x[0][k] * x[1][k];
    expect_float("dot", f[0], dot01, 0);
    expect_float("length", f[1], 13.0f, 1e-5f);

    /* The function's result and inout parameter (scalar layout) and the padded std430 store. */
    for (int j = 0; j < 5; j++)
    {
        float q0, q1, p0, pad;
        memcpy(&q0, ob + OUT_Q + j * 4, 4);
        memcpy(&q1, ob + OUT_Q + 20 + j * 4, 4);
        memcpy(&p0, ib + IN_P + j * 4, 4);
        snprintf(name, sizeof(name), "twice()[%d]", j); expect_float(name, q0, 2 * pin[1][j], 0);
        snprintf(name, sizeof(name), "inout[%d]", j); expect_float(name, q1, 1 + pin[1][j], 0);
        snprintf(name, sizeof(name), "padded std430 store[%d]", j); expect_float(name, p0, 3 * pin[1][j] + 1, 0);
        (void)pad;
    }
    for (int j = 20; j < 32; j++)
    {
        snprintf(name, sizeof(name), "std430 padding byte %d", j);
        EXPECT_EQ(name, ib[IN_P + j], 0xAB);
    }

    float sum = 0;
    for (int j = 0; j < 8; j++)
        sum += x[1][j] * j;
    expect_float("dynamic index", f[2], sum, 0);
    expect_float("mix(bool vector)", f[3], -1.0f + 8.0f, 0);
    EXPECT_EQ("any/all", u[0], 1);
    uint32_t three;
    float three_f = 3.0f;
    memcpy(&three, &three_f, 4);
    EXPECT_EQ("floatBitsToUint", u[1], three);
    expect_float("uintBitsToFloat", f[4], -6.0f, 0);

    for (int j = 0; j < 5; j++)
    {
        int a = abs(iv[j]);
        int mx = iv[j] > ua[1][j] ? iv[j] : ua[1][j];
        int want = (iv[j] >> 1) + (iv[j] & 6) + a % 3 + a + mx - ua[0][j];
        snprintf(name, sizeof(name), "int vector[%d]", j);
        EXPECT_EQ(name, (int32_t)u[2 + j], (unsigned long long)(uint32_t)want);
    }
    for (int j = 0; j < 9; j++)
    {
        snprintf(name, sizeof(name), "uint8 vector[%d]", j);
        EXPECT_EQ(name, u[7 + j], (uint8_t)(j + 250));
    }
    for (int j = 0; j < 6; j++)
    {
        snprintf(name, sizeof(name), "float16 vector[%d]", j);
        expect_float(name, f[5 + j], hin[j] * 2 + 0.5f, 0);
    }
    for (int j = 0; j < 5; j++)
    {
        uint32_t k = push.k[j];
        snprintf(name, sizeof(name), "push constant vector[%d]", j);
        EXPECT_EQ(name, u[16 + j], k * 3 + __builtin_popcount(k) + __builtin_ctz(k));
    }
    expect_float("std140 vector", f[11], uc[5] + uc[0], 0);
    expect_float("one-component vector", f[12], 2 * push.s, 0);
    expect_float("length(normalize())", f[13], 1.0f, 1e-5f);
    expect_float("sin^2 + cos^2", f[14], 1.0f, 1e-5f);
    EXPECT_EQ("float to int", u[21], (uint32_t)((int)(x[1][0] * 1.5f) + (int)(x[1][7] * 1.5f)));
    expect_float("construct", f[15], x[0][1] + x[1][7], 0);

    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
