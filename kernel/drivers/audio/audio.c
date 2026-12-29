#include <ciel/audio/output.h>
#include <ciel/audio/audio.h>
#include <ciel/audio/user_audio.h>
#include <arch/platform.h>
#include <ciel/core/bus.h>
#include <ciel/mm/dma.h>
#include <ciel/device/driver.h>
#include <ciel/kernel.h>
#include <ciel/device/pci.h>
#include <ciel/sched/spinlock.h>
#include <ciel/lib/string.h>
#include <ciel/sched/timer.h>

#define MELODY_RATE 22050u
static const queued_output_t *queued;
static bool         available;
static cyclic_output_t cyclic;
static unsigned input_rate, phase, completed, next, used[PERIODS];
static dma_buffer_t samples;
static uint32_t queued_frames;
static uint64_t played_frames;
static uint32_t submitted_frames;
static bool stream_active;
static bool stream_paused;
static bool stream_draining;
static bool dma_running;
static uint64_t melody_deadline;
static uint8_t volume = 80;
static bool muted;
/* Serialize queue updates with DMA completion. Never wait for playback
 * or sleep while holding this lock. */
static spinlock_t audio_lock = SPINLOCK_INIT;

bool audio_attach_cyclic(kernel_device_t *device, cyclic_init_t init)
{
    if (available || !dma_alloc(&samples, QUEUE_FRAMES * 4))
        return false;
    if (!init(device, &cyclic)) {
        dma_free(&samples);
        cyclic = (cyclic_output_t){0};
        return false;
    }
    available = true;
    return true;
}

bool audio_attach_queue(const queued_output_t *ops, const dma_buffer_t *buffer)
{
    if (available || !ops || !buffer || !buffer->virt || buffer->size < QUEUE_FRAMES * 4)
        return false;
    samples = *buffer;
    queued = ops;
    available = true;
    bus_publish(&(bus_event_t){ BUS_AUDIO_CHANGED, volume, muted, 0 });
    return true;
}

bool audio_available(void)
{
    return available;
}

void audio_set_volume(uint8_t value)
{
    volume = value > 100 ? 100 : value;
    if (!available)
        return;
    if (queued)
        queued->volume(volume, muted);
    bus_publish(&(bus_event_t){ BUS_AUDIO_CHANGED, volume, muted, 0 });
}

uint8_t audio_get_volume(void) { return volume; }

void audio_set_muted(bool value)
{
    muted = value;
    audio_set_volume(volume);
}

bool audio_is_muted(void) { return muted; }

/* Callers below must hold audio_lock. */
static void audio_stream_stop_locked(void)
{
    if (cyclic.pcm)
        cyclic.run(false);
    else if (available)
        queued->stop();
    stream_active = false;
    stream_paused = false;
    stream_draining = false;
    melody_deadline = 0;
    dma_running = false;
    queued_frames = 0;
    submitted_frames = 0;
}

void audio_detach_queue(const queued_output_t *ops)
{
    bool saved = spin_lock_irqsave(&audio_lock);
    if (!ops || queued != ops) {
        spin_unlock_irqrestore(&audio_lock, saved);
        return;
    }
    audio_stream_stop_locked();
    user_audio_disconnect();
    available = false;
    queued = NULL;
    samples = (dma_buffer_t){0};
    spin_unlock_irqrestore(&audio_lock, saved);
    bus_publish(&(bus_event_t){ BUS_AUDIO_CHANGED, volume, muted, 0 });
}

bool audio_stream_start(const audio_format_t *format)
{
    if (!available || !format || format->channels != 2 ||
        format->bits_per_sample != 16 || format->sample_rate < 8000 ||
        format->sample_rate > 48000)
        return false;

    bool saved = spin_lock_irqsave(&audio_lock);
    audio_stream_stop_locked();
    if (cyclic.pcm) {
        input_rate = format->sample_rate;
        phase = completed = next = 0;
        memset(used, 0, sizeof(used));
        memset(cyclic.pcm, 0, PAGE_SIZE * PERIODS);
        if (!cyclic.prepare()) {
            spin_unlock_irqrestore(&audio_lock, saved);
            return false;
        }
    } else {
        queued->start(format->sample_rate);
    }
    queued_frames = 0;
    played_frames = 0;
    submitted_frames = 0;
    stream_active = true;
    stream_paused = false;
    stream_draining = false;
    dma_running = false;
    spin_unlock_irqrestore(&audio_lock, saved);
    return true;
}

size_t audio_stream_write(const int16_t *input, size_t frames)
{
    if (!input || frames == 0)
        return 0;

    bool saved = spin_lock_irqsave(&audio_lock);
    if (!stream_active) {
        spin_unlock_irqrestore(&audio_lock, saved);
        return 0;
    }
    size_t capacity = QUEUE_FRAMES - queued_frames;
    if (frames > capacity)
        frames = capacity;
    int16_t *output = (int16_t *)samples.virt;
    size_t write_at = (played_frames + queued_frames) % QUEUE_FRAMES;
    size_t first = MIN(frames, QUEUE_FRAMES - write_at);
    memcpy(output + 2 * write_at, input, first * 4);
    if (first < frames)
        memcpy(output, input + first * 2, (frames - first) * 4);
    queued_frames += (uint32_t)frames;
    spin_unlock_irqrestore(&audio_lock, saved);
    return frames;
}

/* HDA and AudioPCI report positions within a looping DMA buffer. Retire
 * source frames only once playback has passed their entire output period. */
static void cyclic_poll(void)
{
    if (dma_running) {
        unsigned position = cyclic.position();
        while (completed != position) {
            played_frames += used[completed];
            queued_frames -= used[completed];
            submitted_frames -= used[completed];
            used[completed] = 0;
            memset(cyclic.pcm + completed * PERIOD * 2, 0, PAGE_SIZE);
            if (cyclic.commit)
                cyclic.commit(completed);
            completed = (completed + 1) % PERIODS;
        }
        if (!submitted_frames) {
            cyclic.run(false);
            dma_running = false;
            next = completed;
        }
    }
    const int16_t *input = samples.virt;
    unsigned gain = muted ? 0 : volume;
    unsigned left = queued_frames - submitted_frames;
    while (left && !used[next] && (!dma_running || next != completed)) {
        unsigned need = (phase + PERIOD * input_rate + cyclic.rate - 1) / cyclic.rate;
        if (!stream_draining && left < need)
            break;
        int16_t *out = cyclic.pcm + next * PERIOD * 2;
        for (unsigned i = 0; i < PERIOD && left; i++) {
            unsigned j = (played_frames + submitted_frames) % QUEUE_FRAMES;
            out[2 * i] = (int)input[2 * j] * (int)gain / 100;
            out[2 * i + 1] = (int)input[2 * j + 1] * (int)gain / 100;
            phase += input_rate;
            while (phase >= cyclic.rate) {
                phase -= cyclic.rate;
                if (left) {
                    used[next]++;
                    submitted_frames++;
                    left--;
                }
            }
        }
        if (cyclic.commit)
            cyclic.commit(next);
        next = (next + 1) % PERIODS;
    }
    if (!dma_running && submitted_frames) {
        __atomic_thread_fence(__ATOMIC_RELEASE);
        cyclic.run(true);
        dma_running = true;
    }
}

/* Caller must hold audio_lock. */
static void audio_poll_locked(void)
{
    if (!stream_active || stream_paused)
        return;

    if (cyclic.pcm) {
        cyclic_poll();
    } else {
        unsigned retired = queued->poll(played_frames, queued_frames, stream_draining);
        if (retired <= queued_frames) {
            played_frames += retired;
            queued_frames -= retired;
        }
    }
}

bool audio_needs_poll(void)
{
    return stream_active && !stream_paused;
}

void audio_poll(void)
{
    bool saved = spin_lock_irqsave(&audio_lock);
    audio_poll_locked();
    if (melody_deadline && (!queued_frames || timer_ticks() >= melody_deadline))
        audio_stream_stop_locked();
    spin_unlock_irqrestore(&audio_lock, saved);
}

void audio_stream_pause(bool paused)
{
    bool saved = spin_lock_irqsave(&audio_lock);
    stream_paused = paused;
    if (cyclic.pcm) {
        if (dma_running)
            cyclic.run(!paused);
    } else if (available && stream_active)
        queued->pause(paused);
    spin_unlock_irqrestore(&audio_lock, saved);
}

void audio_stream_stop(void)
{
    bool saved = spin_lock_irqsave(&audio_lock);
    audio_stream_stop_locked();
    spin_unlock_irqrestore(&audio_lock, saved);
}

size_t audio_stream_queued_frames(void)
{
    bool saved = spin_lock_irqsave(&audio_lock);
    size_t queued = queued_frames;
    spin_unlock_irqrestore(&audio_lock, saved);
    return queued;
}
size_t audio_stream_capacity_frames(void)
{
    return QUEUE_FRAMES;
}
uint64_t audio_stream_position(void)
{
    bool saved = spin_lock_irqsave(&audio_lock);
    uint64_t position = played_frames;
    spin_unlock_irqrestore(&audio_lock, saved);
    return position;
}

void audio_stream_drain(void)
{
    bool saved = spin_lock_irqsave(&audio_lock);
    if (stream_active) {
        stream_draining = true;
        audio_poll_locked();
    }
    spin_unlock_irqrestore(&audio_lock, saved);
}

bool audio_play_doremi(void)
{
    static const uint16_t notes[] = { 262, 294, 330, 349, 392, 440, 494, 523 };
    audio_format_t format = { MELODY_RATE, 2, 16 };
    int16_t buffer[128 * 2];
    /* The complete two-second scale fits in the PCM queue. Let normal
     * polling retire it; a stalled DAC must not monopolize the CPU. */
    if (stream_active || !audio_stream_start(&format))
        return false;
    for (size_t note = 0; note < ARRAY_SIZE(notes); note++) {
        uint32_t period = MELODY_RATE / notes[note];
        for (uint32_t sent = 0; sent < MELODY_RATE / 4;) {
            size_t count = MIN((uint32_t)ARRAY_SIZE(buffer) / 2,
                               MELODY_RATE / 4 - sent);
            for (size_t i = 0; i < count; i++) {
                int16_t value = ((sent + i) % period < period / 2) ? 10000 : -10000;
                buffer[i * 2] = value; buffer[i * 2 + 1] = value;
            }
            if (audio_stream_write(buffer, count) != count) {
                audio_stream_stop();
                return false;
            }
            sent += count;
        }
    }
    melody_deadline = timer_ticks() + 3500;
    audio_stream_drain();
    return true;
}
