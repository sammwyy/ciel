#include <ciel/mm/memory_policy.h>

static const memory_policy_t compact = { "compact", 8, false };
static const memory_policy_t standard = { "standard", 32, true };
static const memory_policy_t expanded = { "expanded", 128, true };
static const memory_policy_t *active = &compact;

void memory_policy_init(uint64_t available)
{
    uint64_t mib = available >> 20;
    active = mib >= 24 ? &expanded : mib >= 8 ? &standard : &compact;
}

const memory_policy_t *memory_policy(void)
{
    return active;
}
