#ifndef CIEL_AML_H
#define CIEL_AML_H

#include <ciel/device/battery.h>

/* Boot-lifetime namespace references. Only the BSP calls these services. */
typedef struct {
    void *node[4];
    unsigned count;
    bool overflow;
} aml_nodes_t;

typedef struct {
    aml_nodes_t batteries, adapters, lids, zones, panels;
    bool (*status)(void *, uint32_t *);
    bool (*integer)(void *, const char *, uint32_t *);
    unsigned (*package)(void *, const char *, uint32_t *, unsigned, bool);
    bool (*brightness)(void *, unsigned);
    void (*smart_read)(ciel_battery_t *);
    void (*poweroff)(void);
} aml_services_t;

bool aml_publish(const aml_services_t *services);
const aml_services_t *aml_services(void);
typedef unsigned (*panel_video_fn)(unsigned requested);
void panel_video_attach(panel_video_fn video, unsigned levels);
void panel_lid_attach(unsigned (*lid)(void));
void panel_thermal_attach(void (*thermal)(uint32_t *));
void panel_poll(uint64_t now);
const ciel_panel_t *panel_status(void);
bool panel_request(unsigned index);

#endif
