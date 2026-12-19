/* GPU test: Metal Reflex (VK_NV_low_latency2).
 *
 * A "game" that the GPU limits: each frame it spends a little time on the CPU, submits copies that keep the GPU busy
 * for much longer, and presents. Without a low latency mode it runs ahead: frames wait behind the one the GPU is
 * drawing. With the mode on, each sleep ends late enough that a frame's work arrives as the GPU becomes free, so the
 * time from the start of a frame to the end of its GPU work is about one frame of CPU plus one of GPU, and no longer
 * grows with the queue. The frame rate has to stay what the GPU gives.
 *
 * Also: the frame limit (minimumIntervalUs), the timings reported for the markers, and the sleep's semaphore. */
#include "vkcommon.h"
#include <mach/mach_time.h>
#include <unistd.h>

#define SIZE (48u << 20)
#define FRAMES 60
#define AHEAD 3     /* frames a program lets itself run ahead of the GPU, as a swapchain of three images does */

static uint64_t now_us(void)
{
    static mach_timebase_info_data_t tb;
    if (!tb.denom) mach_timebase_info(&tb);
    return mach_absolute_time() * tb.numer / tb.denom / 1000;
}

struct game {
    struct vkctx *c;
    struct vkbuf a, b;
    VkSemaphore sleeper;
    uint64_t sleeps;
    VkFence fences[FRAMES];
    uint64_t began[FRAMES];
};

/* One run of FRAMES frames. Returns the average time, in microseconds, from the start of a frame's simulation to the
 * end of its work on the GPU; *fps gets the frame rate. */
static uint64_t run(struct game *g, VkBool32 low_latency, uint32_t min_interval_us, double *fps, uint64_t first_id)
{
    struct vkctx *c = g->c;
    VkLatencySleepModeInfoNV mode = { VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV };
    mode.lowLatencyMode = low_latency;
    mode.lowLatencyBoost = low_latency;
    mode.minimumIntervalUs = min_interval_us;
    CHECK(vkSetLatencySleepModeNV(c->device, VK_NULL_HANDLE, &mode));

    VkBufferCopy region = { 0, 0, SIZE };
    VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    uint64_t total = 0;
    for (int i = 0; i < FRAMES; i++) {
        uint64_t id = first_id + i;
        /* the sleep, and the wait on what it signals */
        VkLatencySleepInfoNV sleep = { VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV };
        sleep.signalSemaphore = g->sleeper;
        sleep.value = ++g->sleeps;
        CHECK(vkLatencySleepNV(c->device, VK_NULL_HANDLE, &sleep));
        VkSemaphoreWaitInfo wait = { VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO };
        wait.semaphoreCount = 1;
        wait.pSemaphores = &g->sleeper;
        wait.pValues = &sleep.value;
        VkResult r = vkWaitSemaphores(c->device, &wait, 1000000000ull);
        if (r) { printf("  the sleep's semaphore was not signaled: %d\n", r); failures++; }

        VkSetLatencyMarkerInfoNV marker = { VK_STRUCTURE_TYPE_SET_LATENCY_MARKER_INFO_NV };
        marker.presentID = id;
        marker.marker = VK_LATENCY_MARKER_SIMULATION_START_NV;
        vkSetLatencyMarkerNV(c->device, VK_NULL_HANDLE, &marker);
        g->began[i] = now_us();
        usleep(2000); /* the simulation */
        marker.marker = VK_LATENCY_MARKER_SIMULATION_END_NV;
        vkSetLatencyMarkerNV(c->device, VK_NULL_HANDLE, &marker);
        marker.marker = VK_LATENCY_MARKER_RENDERSUBMIT_START_NV;
        vkSetLatencyMarkerNV(c->device, VK_NULL_HANDLE, &marker);

        VkCommandBuffer cb = vkctx_begin(c);
        for (int k = 0; k < 6; k++) vkCmdCopyBuffer(cb, g->a.buffer, g->b.buffer, 1, &region);
        vkEndCommandBuffer(cb);
        VkLatencySubmissionPresentIdNV pid = { VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV };
        pid.presentID = id;
        VkSubmitInfo info = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
        info.pNext = &pid;
        info.commandBufferCount = 1;
        info.pCommandBuffers = &cb;
        CHECK(vkCreateFence(c->device, &fi, NULL, &g->fences[i]));
        CHECK(vkQueueSubmit(c->queue, 1, &info, g->fences[i]));
        marker.marker = VK_LATENCY_MARKER_RENDERSUBMIT_END_NV;
        vkSetLatencyMarkerNV(c->device, VK_NULL_HANDLE, &marker);

        /* a present of nothing: it ends the frame */
        marker.marker = VK_LATENCY_MARKER_PRESENT_START_NV;
        vkSetLatencyMarkerNV(c->device, VK_NULL_HANDLE, &marker);
        VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        vkQueuePresentKHR(c->queue, &present);
        marker.marker = VK_LATENCY_MARKER_PRESENT_END_NV;
        vkSetLatencyMarkerNV(c->device, VK_NULL_HANDLE, &marker);

        /* what a swapchain does to a program that runs ahead: it waits for the frame AHEAD frames back */
        if (i >= AHEAD) CHECK(vkWaitForFences(c->device, 1, &g->fences[i - AHEAD], VK_TRUE, 5000000000ull));
    }
    for (int i = 0; i < FRAMES; i++) {
        CHECK(vkWaitForFences(c->device, 1, &g->fences[i], VK_TRUE, 5000000000ull));
    }
    uint64_t end = now_us();
    /* frame starts only: what is still on the GPU after the last one is not the frame rate */
    *fps = (FRAMES - 1) * 1.0e6 / (double)(g->began[FRAMES - 1] - g->began[0]);
    if (getenv("REFLEX_TEST_VERBOSE")) {
        uint64_t longest = 0;
        for (int i = 1; i < FRAMES; i++) if (g->began[i] - g->began[i - 1] > longest) longest = g->began[i] - g->began[i - 1];
        printf("    %d frames in %.1f ms, the last GPU work %.1f ms after the last start, longest frame %.1f ms\n", FRAMES,
               (g->began[FRAMES - 1] - g->began[0]) / 1000.0, (end - g->began[FRAMES - 1]) / 1000.0, longest / 1000.0);
    }

    /* the latency of each frame, from the driver's own report of when the GPU finished it */
    VkLatencyTimingsFrameReportNV reports[64];
    memset(reports, 0, sizeof(reports));
    for (int i = 0; i < 64; i++) reports[i].sType = VK_STRUCTURE_TYPE_LATENCY_TIMINGS_FRAME_REPORT_NV;
    VkGetLatencyMarkerInfoNV get = { VK_STRUCTURE_TYPE_GET_LATENCY_MARKER_INFO_NV };
    get.timingCount = 64;
    get.pTimings = reports;
    vkGetLatencyTimingsNV(c->device, VK_NULL_HANDLE, &get);
    int counted = 0;
    for (uint32_t i = 0; i < get.timingCount; i++) {
        const VkLatencyTimingsFrameReportNV *t = &reports[i];
        if (t->presentID < first_id + 10 || t->presentID >= first_id + FRAMES) continue; /* not the first ten */
        if (!t->simStartTimeUs || !t->gpuRenderEndTimeUs || t->gpuRenderEndTimeUs < t->gpuRenderStartTimeUs ||
            t->gpuRenderStartTimeUs < t->simStartTimeUs || t->renderSubmitEndTimeUs < t->renderSubmitStartTimeUs ||
            t->presentEndTimeUs < t->presentStartTimeUs) {
            printf("  frame %llu: times out of order (sim %llu, submit %llu-%llu, gpu %llu-%llu)\n",
                   (unsigned long long)t->presentID, (unsigned long long)t->simStartTimeUs,
                   (unsigned long long)t->renderSubmitStartTimeUs, (unsigned long long)t->renderSubmitEndTimeUs,
                   (unsigned long long)t->gpuRenderStartTimeUs, (unsigned long long)t->gpuRenderEndTimeUs);
            failures++;
            continue;
        }
        total += t->gpuRenderEndTimeUs - t->simStartTimeUs;
        counted++;
    }
    for (int i = 0; i < FRAMES; i++) vkDestroyFence(c->device, g->fences[i], NULL);
    if (counted < FRAMES - 20) { printf("  only %d frames were reported\n", counted); failures++; return 0; }
    return total / counted;
}

int main(void)
{
    struct vkctx c;
    VkPhysicalDeviceVulkan12Features f12 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    f12.timelineSemaphore = VK_TRUE;
    VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12 };
    static const char *const de[] = { "VK_KHR_portability_subset", "VK_KHR_swapchain", "VK_NV_low_latency2" };
    vkctx_init(&c, &f2, de, 3);

    struct game g = { &c };
    g.a = vkctx_buffer(&c, SIZE, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    g.b = vkctx_buffer(&c, SIZE, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    VkSemaphoreTypeCreateInfo ti = { VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO };
    ti.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo si = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &ti };
    CHECK(vkCreateSemaphore(c.device, &si, NULL, &g.sleeper));

    double fps_off, fps_on, fps_limit;
    uint64_t off = run(&g, VK_FALSE, 0, &fps_off, 1000);
    uint64_t on = run(&g, VK_TRUE, 0, &fps_on, 2000);
    printf("  off: %.1f ms from simulation to GPU end at %.1f fps\n", off / 1000.0, fps_off);
    printf("  on:  %.1f ms from simulation to GPU end at %.1f fps\n", on / 1000.0, fps_on);
    /* The queue is gone: latency falls by a good part of it, and the frame rate holds. */
    if (!(on * 10 < off * 7)) { printf("  low latency mode did not shorten the latency by 30%%\n"); failures++; }
    if (!(fps_on > fps_off * 0.9)) { printf("  low latency mode cost more than 10%% of the frame rate\n"); failures++; }

    /* A limit of 20 frames a second, with the mode off. */
    run(&g, VK_FALSE, 50000, &fps_limit, 3000);
    printf("  limit of 20: %.1f fps\n", fps_limit);
    if (!(fps_limit > 19.0 && fps_limit < 20.5)) { printf("  the frame limit does not hold\n"); failures++; }

    printf(failures ? "reflex: %d FAILED\n" : "reflex: passed\n", failures);
    return failures != 0;
}
