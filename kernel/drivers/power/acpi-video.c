/* ACPI Appendix B: _BCL values are firmware units, not percentages. */
#include <ciel/core/module.h>
#include <ciel/device/aml.h>

static const aml_services_t *aml;
static void *panel;
static unsigned levels[32], count;

static unsigned update(unsigned index)
{
    uint32_t value;
    if (index && (index > count || !aml->brightness(panel, levels[index - 1])))
        return 0;
    if (aml->integer(panel, "_BQC", &value))
        for (unsigned i = 0; i < count; i++)
            if (levels[i] == value)
                return i + 1;
    return 0;
}

static bool start(void)
{
    aml = aml_services();
    if (!aml || aml->panels.count != 1 || aml->panels.overflow)
        return false;
    panel = aml->panels.node[0];
    uint32_t list[34];
    unsigned n = aml->package(panel, "_BCL", list, ARRAY_SIZE(list), false);
    /* Skip AC/DC defaults. Avoid levels that can turn the backlight off. */
    for (unsigned i = 2; i < n; i++) {
        if (!list[i] || list[i] == UINT32_MAX)
            continue;
        unsigned j = 0;
        while (j < count && levels[j] < list[i])
            j++;
        if (j < count && levels[j] == list[i])
            continue;
        for (unsigned k = count; k > j; k--)
            levels[k] = levels[k-1];
        levels[j] = list[i];
        count++;
    }
    if (count < 2 || !update(0))
        return false;
    panel_video_attach(update, count);
    return true;
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, cleanup};
