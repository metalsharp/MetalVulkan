/* GPU test: events that are set, reset and waited for in separate submissions, encoded while the GPU still runs the
 * ones before. Each has to build on what the earlier ones will leave behind, not on what the GPU has got to: otherwise
 * a set or a reset is dropped, and the wait after it never ends. */
#include "vkcommon.h"

#define SIZE (64u << 20)
#define TIMEOUT 5000000000ull

static void submit(struct vkctx *c, VkCommandBuffer cb, VkFence fence)
{
    VkSubmitInfo info = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    info.commandBufferCount = 1;
    info.pCommandBuffers = &cb;
    vkEndCommandBuffer(cb);
    CHECK(vkQueueSubmit(c->queue, 1, &info, fence));
}

static void check_status(struct vkctx *c, VkEvent event, VkResult want, const char *what)
{
    VkResult got = vkGetEventStatus(c->device, event);
    if (got == want) return;
    printf("  %s: event status %d, expected %d\n", what, got, want);
    failures++;
}

int main(void)
{
    const VkPipelineStageFlags all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    struct vkctx c;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    static const char *const de[] = { "VK_KHR_portability_subset" };
    vkctx_init(&c, &f2, de, 1);

    VkEvent event;
    VkEventCreateInfo ei = { VK_STRUCTURE_TYPE_EVENT_CREATE_INFO };
    CHECK(vkCreateEvent(c.device, &ei, NULL, &event));
    VkFence fence;
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    CHECK(vkCreateFence(c.device, &fi, NULL, &fence));
    struct vkbuf a = vkctx_buffer(&c, SIZE, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    struct vkbuf b = vkctx_buffer(&c, SIZE, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkBufferCopy region = { 0, 0, SIZE };

    /* A set event, then: copies that keep the GPU busy and a reset; a set; and a wait. */
    CHECK(vkSetEvent(c.device, event));
    check_status(&c, event, VK_EVENT_SET, "set on the CPU");
    VkCommandBuffer cb = vkctx_begin(&c);
    for (int i = 0; i < 8; i++) vkCmdCopyBuffer(cb, a.buffer, b.buffer, 1, &region);
    vkCmdResetEvent(cb, event, all);
    submit(&c, cb, VK_NULL_HANDLE);
    cb = vkctx_begin(&c);
    vkCmdSetEvent(cb, event, all);
    submit(&c, cb, VK_NULL_HANDLE);
    cb = vkctx_begin(&c);
    vkCmdWaitEvents(cb, 1, &event, all, all, 0, NULL, 0, NULL, 0, NULL);
    submit(&c, cb, fence);
    VkResult r = vkWaitForFences(c.device, 1, &fence, VK_TRUE, TIMEOUT);
    if (r) { printf("  reset, set, wait: fence wait returned %d\n", r); failures++; }
    check_status(&c, event, VK_EVENT_SET, "reset and set on the GPU");

    /* The same, ending with a reset, and a wait for the event to be set on the CPU. */
    vkResetFences(c.device, 1, &fence);
    cb = vkctx_begin(&c);
    for (int i = 0; i < 8; i++) vkCmdCopyBuffer(cb, a.buffer, b.buffer, 1, &region);
    vkCmdResetEvent(cb, event, all);
    submit(&c, cb, VK_NULL_HANDLE);
    cb = vkctx_begin(&c);
    vkCmdSetEvent(cb, event, all);
    submit(&c, cb, VK_NULL_HANDLE);
    cb = vkctx_begin(&c);
    vkCmdResetEvent(cb, event, all);
    submit(&c, cb, fence);
    r = vkWaitForFences(c.device, 1, &fence, VK_TRUE, TIMEOUT);
    if (r) { printf("  reset, set, reset: fence wait returned %d\n", r); failures++; }
    check_status(&c, event, VK_EVENT_RESET, "reset on the GPU");

    vkResetFences(c.device, 1, &fence);
    cb = vkctx_begin(&c);
    vkCmdWaitEvents(cb, 1, &event, VK_PIPELINE_STAGE_HOST_BIT, all, 0, NULL, 0, NULL, 0, NULL);
    submit(&c, cb, fence);
    r = vkWaitForFences(c.device, 1, &fence, VK_TRUE, 100000000ull);
    if (r != VK_TIMEOUT) { printf("  the wait for an event that is not set returned %d\n", r); failures++; }
    CHECK(vkSetEvent(c.device, event));
    r = vkWaitForFences(c.device, 1, &fence, VK_TRUE, TIMEOUT);
    if (r) { printf("  the wait for the CPU returned %d\n", r); failures++; }

    printf("%s (%d failures)\n", failures ? "FAIL" : "PASS", failures);
    fflush(stdout);
    _Exit(failures ? 1 : 0);    /* a wait that never ends would keep vkDestroyDevice from returning */
}
