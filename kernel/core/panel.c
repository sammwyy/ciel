/* Keep AML off syscall and interrupt stacks. Only the BSP samples firmware. */
#include <ciel/device/aml.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>

static const aml_services_t *provider;
static ciel_panel_t state;
static panel_video_fn video;
static unsigned (*lid)(void);
static void (*thermal)(uint32_t *);
static unsigned requested, restore;

bool aml_publish(const aml_services_t *services)
{
    if (provider || !services)
        return false;
    provider = services;
    return true;
}

const aml_services_t *aml_services(void) { return provider; }
void panel_lid_attach(unsigned (*read)(void)) { lid = read; }
void panel_thermal_attach(void (*read)(uint32_t *)) { thermal = read; }
const ciel_panel_t *panel_status(void) { return &state; }

void panel_video_attach(panel_video_fn read, unsigned levels)
{
    video = read;
    state.levels = levels;
}

bool panel_request(unsigned index)
{
    if (!video || !index || index > state.levels || state.lid == CIEL_LID_CLOSED)
        return false;
    requested = index;
    return true;
}

void panel_poll(uint64_t now)
{
    static uint64_t next, next_thermal;
    if ((!lid && !video && !thermal) || (!requested && now < next))
        return;
    next = now + 1000;
    ciel_panel_t sample = state;
    if (thermal && now >= next_thermal) {
        next_thermal = now + 5000;
        thermal(sample.temperature);
    }
    if (lid)
        sample.lid = lid();
    if (video) {
        /* Only dim an identified internal panel on a definite transition.
         * Missing lid data must not strand the user at minimum brightness. */
        if (sample.lid == CIEL_LID_CLOSED) {
            requested = 0;
            if (state.lid == CIEL_LID_OPEN && state.brightness > 1 && !restore) {
                restore = state.brightness;
                requested = 1;
            }
        } else if (restore) {
            requested = restore;
            restore = 0;
        }
        sample.brightness = video(requested);
        if (requested && sample.brightness != requested)
            klog("[acpi] brightness readback failed for level %u\n", requested);
        requested = 0;
    }
    if (memcmp(&state, &sample, sizeof(state))) {
        state = sample;
        klog("[acpi] lid=%u brightness=%u/%u zones=%u,%u,%u,%u\n", state.lid,
             state.brightness, state.levels, state.temperature[0], state.temperature[1],
             state.temperature[2], state.temperature[3]);
    }
}
