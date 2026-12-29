#include <ciel/core/module.h>
#include <ciel/device/aml.h>

static const aml_services_t *aml;

static unsigned read_lid(void)
{
    uint32_t value;
    if (!aml->integer(aml->lids.node[0], "_LID", &value))
        return CIEL_LID_UNKNOWN;
    return value ? CIEL_LID_OPEN : CIEL_LID_CLOSED;
}

static bool start(void)
{
    aml = aml_services();
    if (!aml || aml->lids.count != 1)
        return false;
    panel_lid_attach(read_lid);
    return true;
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, cleanup};
