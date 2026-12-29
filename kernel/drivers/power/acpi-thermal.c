#include <ciel/core/module.h>
#include <ciel/device/aml.h>

static const aml_services_t *aml;

static void sample(uint32_t *temperatures)
{
    for (unsigned i = 0; i < aml->zones.count; i++) {
        uint32_t t;
        temperatures[i] = aml->integer(aml->zones.node[i], "_TMP", &t) &&
                          t >= 2000 && t <= 5000 ? t : 0;
    }
}

static bool start(void)
{
    aml = aml_services();
    if (!aml || !aml->zones.count)
        return false;
    panel_thermal_attach(sample);
    return true;
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, cleanup};
