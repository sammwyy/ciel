/* In-kernel self tests.
 *
 * Run when the boot command line contains "selftest" (the second boot
 * selection). These exercise the same filesystem code the host test
 * harness covers, but inside the real kernel with the real heap, which is
 * what catches allocator problems the host build cannot see.
 *
 * Results go to the serial log; the count of failures is returned so the
 * boot sequence can report it on screen.
 */

#include <arch/platform.h>
#include <ciel/fs/vfs.h>
#include <ciel/fs/catalog.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include <ciel/mm/memory.h>
#include <ciel/fs/path.h>
#include <ciel/sched/queue.h>
#include <ciel/sched/runloop.h>
#include <ciel/core/selftest.h>
#include <ciel/lib/string.h>
#include <ciel/sched/sync.h>
#include <ciel/sched/thread.h>
#include "../../desktop/window_manager/tiles.h"

static int checks;
static int failures;
static volatile uint32_t thread_probe;
static volatile uint32_t preempt_a_phase; /* 0: waiting, 1: busy, 2: done */
static volatile uint32_t preempt_interleaved;

static void check(bool condition, const char *what)
{
    checks++;
    if (!condition) {
        failures++;
        klog("[test] FAIL %s\n", what);
    }
}

static void check_str(const char *actual, const char *expected,
                      const char *what)
{
    checks++;
    if (strcmp(actual, expected) != 0) {
        failures++;
        klog("[test] FAIL %s\n       expected \"%s\"\n       actual   \"%s\"\n",
             what, expected, actual);
    }
}

static void test_pixels(void)
{
    if (!arch_pixel_simd())
        return;
    uint32_t row[96];
    for (unsigned n = 64; n < 80; n++) {
        for (unsigned i = 0; i < ARRAY_SIZE(row); i++)
            row[i] = i;
        arch_copy_pixels(row + 1, row + 3, n);
        bool ok = row[0] == 0 && row[n + 1] == n + 1;
        for (unsigned i = 1; i <= n; i++)
            ok &= row[i] == i + 2;
        check(ok, "unaligned overlapping SIMD pixel copy");
        arch_fill_pixels(row + 1, 0x123456, n);
        ok = row[0] == 0 && row[n + 1] == n + 1;
        for (unsigned i = 1; i <= n; i++)
            ok &= row[i] == 0x123456;
        check(ok, "clipped SIMD fill");
    }
    if (arch_avx2) {
        uint32_t prior[8], restored[8];
        __asm__ volatile("vmovdqu %%ymm0,%0; vmovdqu %1,%%ymm0"
                         : "=m"(prior) : "m"(row));
        arch_fill_pixels(row + 32, 0x123456, 64);
        arch_copy_pixels(row + 16, row + 32, 64);
        __asm__ volatile("vmovdqu %%ymm0,%0; vmovdqu %1,%%ymm0"
                         : "=m"(restored) : "m"(prior));
        check(!memcmp(restored, row, sizeof(restored)), "pixel paths preserve live YMM0");
    }
}

static uint32_t pattern(unsigned x, unsigned y)
{
    /* Adjacent solid, RLE and raw tiles. */
    return x < 64 ? 0x123456 : x < 128 ? y : (y << 12) | x;
}

static void test_tile_workers(void)
{
    enum { W = 255, H = 383, OUT = 419 };
    tile_surface_t *surface = tiles_create(W, H);
    uint32_t *pixels = kmalloc(OUT * OUT * sizeof(*pixels));
    if (!surface || !pixels) {
        check(false, "allocate tile exercise");
        goto done;
    }
    for (unsigned y = 0; y < H; y += 64)
        for (unsigned x = 0; x < W; x += 64) {
            unsigned w = MIN(64u, W - x), h = MIN(64u, H - y);
            ciel_gui_tile_t tile = {.x = x, .y = y, .width = w, .height = h};
            for (unsigned i = 0; i < w * h; i++)
                pixels[i] = pattern(x + i % w, y + i / w);
            if (!tiles_put(surface, &tile, pixels)) {
                check(false, "publish mixed tile formats");
                goto done;
            }
        }
    fb_info_t fb = {.width = OUT, .height = OUT, .back = pixels};
    rect_t frame = rect_make(-7, -3, 433, 427), clip = rect_make(1, 2, 417, 416);
    tiles_commit(surface, frame, NULL);
    memset(pixels, 0xff, OUT * OUT * sizeof(*pixels));
    uint32_t start = arch_cycle_sample();
    for (unsigned n = 0; n < 12; n++)
        tiles_preview(surface, frame, clip, &fb);
    klog("[test] preview TSC ticks/frame: %u\n", (arch_cycle_sample() - start) / 12);
    bool intact = true;
    for (unsigned y = 0; y < OUT; y++)
        for (unsigned x = 0; x < OUT; x++) {
            uint32_t expected = rect_contains(clip, x, y) ?
                pattern((x + 7) * W / 433, (y + 3) * H / 427) : UINT32_MAX;
            intact &= pixels[y * OUT + x] == expected;
        }
    check(intact, "clipped fractional tile preview and untouched margins");
done:
    kfree(pixels);
    tiles_free(surface);
}

static void test_heap(void)
{
    uint8_t sample[320];
    for (unsigned i = 0; i < ARRAY_SIZE(sample); i++)
        sample[i] = i;
    memmove(sample + 1, sample + 9, 255);
    bool intact = sample[0] == 0 && sample[256] == 0;
    for (unsigned i = 1; i <= 255; i++)
        intact &= sample[i] == (uint8_t)(i + 8);
    check(intact, "forward unaligned bulk memory move");
    uint8_t *run = pmm_alloc_contig(4);
    check(run != NULL, "reserve a contiguous run");
    if (run) {
        pmm_free_contig(run + PAGE_SIZE, 2);
        uint64_t free_before = pmm_free_bytes();
        check(!pmm_extend_contig(run, 1, 3) && pmm_free_bytes() == free_before,
              "blocked extension leaves free pages untouched");
        check(pmm_extend_contig(run, 1, 2) && pmm_free_bytes() + 2 * PAGE_SIZE == free_before,
              "reclaim a contiguous suffix in place");
        pmm_free_contig(run, 4);
    }

    /* Allocate, write and free a range of sizes; the pattern check catches
     * blocks that overlap. */
    void  *blocks[64];
    size_t sizes[64];

    for (int i = 0; i < 64; i++) {
        sizes[i]  = (size_t)(8 + i * 37);
        blocks[i] = kmalloc(sizes[i]);
        check(blocks[i] != NULL, "kmalloc returns memory");
        if (blocks[i])
            memset(blocks[i], i + 1, sizes[i]);
    }
    for (int i = 0; i < 64; i++) {
        if (!blocks[i])
            continue;
        uint8_t *p  = blocks[i];
        bool     ok = true;
        for (size_t j = 0; j < sizes[i]; j++)
            if (p[j] != (uint8_t)(i + 1))
                ok = false;
        check(ok, "heap blocks do not overlap");
    }
    for (int i = 0; i < 64; i += 2)
        kfree(blocks[i]);
    for (int i = 1; i < 64; i += 2)
        kfree(blocks[i]);

    /* A large allocation forces a fresh arena from the page allocator. */
    void *big = kmalloc(3 * 1024 * 1024);
    check(big != NULL, "kmalloc can serve multi-megabyte requests");
    if (big) {
        memset(big, 0xA5, 3 * 1024 * 1024);
        kfree(big);
    }

    /* krealloc must preserve contents. */
    heap_stats_t before, after;
    heap_get_stats(&before);
    char *s = kmalloc(16);
    strcpy(s, "preserved");
    s = krealloc(s, 4096);
    check(s && strcmp(s, "preserved") == 0, "krealloc keeps the contents");
    heap_get_stats(&after);
    check(after.heap_used - before.heap_used < 2 * PAGE_SIZE,
          "in-place growth returns the unused tail to the heap");
    check(!krealloc(s, SIZE_MAX) && s && strcmp(s, "preserved") == 0,
          "overflowing growth leaves the original allocation intact");
    check(!kmalloc(SIZE_MAX - PAGE_SIZE / 2), "arena rounding cannot wrap");
    kfree(s);
}

static void thread_probe_entry(void *arg)
{
    UNUSED(arg);
    thread_probe = 1;
    bool enabled = irq_save();
    thread_yield();
    check(!(eflags_read() & 0x200), "yield preserves worker interrupt mask");
    irq_restore(enabled);
    thread_probe = 2;
    thread_yield();
    thread_probe = 3;
}

static void test_threads(void)
{
    thread_probe = 0;
    kernel_thread_t *thread = thread_spawn_pinned("selftest", thread_probe_entry,
                                                  NULL);
    check(thread != NULL,
          "thread_spawn creates a kernel thread");
    check(thread_run(1) == 1 && thread_probe == 1,
          "thread starts on its private stack");
    check(eflags_read() & 0x200, "worker interrupt mask does not leak to scheduler");
    sti(); /* Keep the remaining tests running even if the check failed. */
    check(thread_run(1) == 1 && thread_probe == 2,
          "thread_yield returns to the scheduler");
    check(thread_run(1) == 1 && thread_probe == 3 && thread_active() == 0,
          "thread exits and releases its stack");
    check(thread && thread_join(thread) == 0,
          "thread_join reaps a completed thread");
}

static void loop_probe_entry(void *arg)
{
    *(volatile uint32_t *)arg = 1;
}

static void ap_probe(void *arg)
{
    UNUSED(arg);
    thread_block();
    thread_exit_code(42);
}

static void test_ap_wake(void)
{
    /* Do not run the BSP scheduler: both dispatches must come from an AP. */
    kernel_thread_t *worker = thread_spawn("wake-probe", ap_probe, NULL);
    uint64_t deadline = timer_ticks() + 500;
    while (worker && thread_state(worker) != THREAD_BLOCKED && timer_ticks() < deadline)
        arch_idle();
    check(worker && thread_state(worker) == THREAD_BLOCKED, "spawn wakes an idle AP");
    if (!worker)
        return;
    timer_sleep(5);
    thread_wake(worker);
    deadline = timer_ticks() + 500;
    while (thread_state(worker) != THREAD_DEAD && timer_ticks() < deadline)
        arch_idle();
    check(thread_state(worker) == THREAD_DEAD && thread_join(worker) == 42,
          "unblocking a worker wakes an idle AP");
}

static void test_kernel_loop(void)
{
    volatile uint32_t progressed = 0;
    kernel_thread_t *worker = thread_spawn_pinned("loop-selftest",
                                                  loop_probe_entry,
                                                  (void *)&progressed);
    check(worker != NULL, "kernel loop test starts a worker");
    if (!worker)
        return;
    check(!kernel_loop_step(NULL, NULL) && progressed == 1,
          "kernel loop schedules workers without a console or desktop");
    if (progressed)
        check(thread_join(worker) == 0, "kernel loop worker is reaped");
}

static void test_sync_and_queue(void)
{
    void *storage[3];
    kqueue_t queue;
    ksemaphore_t semaphore;
    int a = 1, b = 2, c = 3;
    void *item = NULL;

    kqueue_init(&queue, storage, ARRAY_SIZE(storage));
    check(kqueue_try_push(&queue, &a), "queue accepts first item");
    check(kqueue_try_push(&queue, &b), "queue accepts second item");
    check(kqueue_count(&queue) == 2, "queue reports item count");
    check(kqueue_try_pop(&queue, &item) && item == &a,
          "queue preserves FIFO order");
    check(kqueue_try_push(&queue, &c), "queue wraps its ring indexes");
    check(kqueue_try_pop(&queue, &item) && item == &b,
          "queue returns the second item");
    check(kqueue_try_pop(&queue, &item) && item == &c,
          "queue returns the wrapped item");
    check(!kqueue_try_pop(&queue, &item), "empty queue does not underflow");

    ksemaphore_init(&semaphore, 1, 2);
    check(ksemaphore_try_wait(&semaphore), "semaphore consumes a token");
    check(!ksemaphore_try_wait(&semaphore), "semaphore reports no token");
    ksemaphore_post(&semaphore);
    check(ksemaphore_try_wait(&semaphore), "semaphore wakes token capacity");
}

static void preempt_a_entry(void *arg)
{
    UNUSED(arg);
    /* Require preemption after a cooperative resume, not just on bootstrap. */
    thread_yield();
    preempt_a_phase = 1;
    for (volatile uint32_t i = 0; i < 10000000u; i++)
        ;
    preempt_a_phase = 2;
}

static void preempt_b_entry(void *arg)
{
    UNUSED(arg);
    while (preempt_a_phase == 0)
        thread_yield();
    if (preempt_a_phase == 1)
        preempt_interleaved = 1;
}

static void test_preemption(void)
{
    preempt_a_phase = 0;
    preempt_interleaved = 0;
    kernel_thread_t *a = thread_spawn_pinned("preempt-a", preempt_a_entry, NULL);
    kernel_thread_t *b = thread_spawn_pinned("preempt-b", preempt_b_entry, NULL);
    check(a && b, "preemption test creates workers");
    for (int i = 0; i < 2000 && thread_active(); i++) {
        thread_run(8);
        timer_sleep(1);
    }
    check(preempt_interleaved != 0,
          "PIT preempts a worker after it resumes from yield");
    check(a && thread_join(a) == 0, "preemption worker A joins");
    check(b && thread_join(b) == 0, "preemption worker B joins");
}

static void test_paths(void)
{
    char buf[128];

    path_normalize("/home/./documents/../documents", buf, sizeof(buf));
    check_str(buf, "/home/documents", "path_normalize collapses . and ..");
    path_join("/home", "../tmp/x", buf, sizeof(buf));
    check_str(buf, "/tmp/x", "path_join resolves relative paths");
    path_dirname("/a/b/c.txt", buf, sizeof(buf));
    check_str(buf, "/a/b", "path_dirname");
    check_str(path_basename("/a/b/c.txt"), "c.txt", "path_basename");
}

static void test_filesystem(void)
{
    fs_node_t *node = NULL;

    check(fs_resolve(fs_root(), known_path(CIEL_PATH_HOME), &node) == FS_OK,
          "Live home exists");
    check(fs_resolve(fs_root(), "/system/docs/motd.txt", &node) == FS_OK,
          "/system/docs/motd.txt exists");
    check(fs_resolve(fs_root(), "/nope", &node) == FS_ERR_NOENT,
          "missing paths report FS_ERR_NOENT");

    check(fs_mkdir_p(fs_root(), "/tmp/selftest/a/b", NULL) == FS_OK,
          "mkdir -p creates intermediate directories");
    check(fs_create(fs_root(), "/tmp/selftest/file.txt", &node) == FS_OK,
          "file creation");
    check(fs_write(node, "hello kernel", 12) == FS_OK, "file write");
    check(fs_size(node) == 12, "file size after write");

    check(fs_copy(fs_root(), "/tmp/selftest/file.txt", "/tmp/selftest/copy.txt",
                  false) == FS_OK,
          "file copy");
    fs_node_t *copy = NULL;
    check(fs_resolve(fs_root(), "/tmp/selftest/copy.txt", &copy) == FS_OK,
          "copy exists");
    check(copy && fs_size(copy) == 12, "copy preserves the contents");

    check(fs_move(fs_root(), "/tmp/selftest/copy.txt",
                  "/tmp/selftest/moved.txt") == FS_OK,
          "file rename through move");
    check(fs_resolve(fs_root(), "/tmp/selftest/copy.txt", NULL) ==
              FS_ERR_NOENT,
          "the old name is gone after a move");

    check(fs_remove(fs_root(), "/tmp/selftest", false) == FS_ERR_NOTEMPTY,
          "non-empty directories are not removed without -r");
    check(fs_remove(fs_root(), "/tmp/selftest", true) == FS_OK,
          "recursive remove");
    check(fs_resolve(fs_root(), "/tmp/selftest", NULL) == FS_ERR_NOENT,
          "the tree is gone afterwards");
}

/* The font covers ASCII plus the Latin-1 Supplement, so text carrying
 * accented Western European letters renders instead of falling back to
 * a placeholder glyph. */
static void test_font(void)
{
    bool has_bits;

    has_bits = false;
    for (int i = 0; i < 16; i++)
        if (font8x16['A'][i])
            has_bits = true;
    check(has_bits, "'A' has a non-blank glyph");

    has_bits = false;
    for (int i = 0; i < 16; i++)
        if (font8x16[0xE9][i]) /* e-acute */
            has_bits = true;
    check(has_bits, "0xE9 (e-acute) has a non-blank glyph");

    has_bits = false;
    for (int i = 0; i < 16; i++)
        if (font8x16[0xF1][i]) /* n-tilde */
            has_bits = true;
    check(has_bits, "0xF1 (n-tilde) has a non-blank glyph");
}

/* Linked only on the test medium; never present in production. */
void selftest_fault(unsigned fault)
{
    if (fault == 1)
        __asm__ volatile("xorl %%edx, %%edx; xorl %%ecx, %%ecx; divl %%ecx" ::: "eax", "edx", "ecx", "cc");
    if (fault == 2)
        __asm__ volatile("ud2");
    if (fault == 3)
        __asm__ volatile("movl $0x1234, %%eax; movw %%ax, %%ds" ::: "eax", "memory");
    if (fault == 4)
        panic("test console request");
}

int selftest_run(unsigned cpus)
{
    checks   = 0;
    failures = 0;

    klog("[test] ---- Ciel kernel self-test ----\n");
    uint64_t start = timer_ticks();

    uint64_t us = timer_monotonic_us();
    timer_sleep(4);
    check(timer_monotonic_us() >= us + 3000, "monotonic clock spans active ticks");
    us = timer_monotonic_us();
    timer_idle_until(timer_ticks() + 5);
    check(timer_monotonic_us() >= us, "monotonic clock survives an idle wakeup");

    test_pixels();
    test_tile_workers();
    test_heap();
    test_threads();
    if (cpus > 1)
        test_ap_wake();
    test_kernel_loop();
    test_sync_and_queue();
    test_preemption();
    test_paths();
    test_filesystem();
    test_font();

    uint32_t elapsed = (uint32_t)(timer_ticks() - start);
    klog("[test] %d checks, %d failures, %u ms\n", checks, failures, elapsed);
    klog("[test] ---- self-test %s ----\n", failures ? "FAILED" : "passed");
    return failures;
}
