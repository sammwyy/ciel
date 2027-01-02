#include <ciel/string.h>
#include <stdbool.h>
#include <ciel/api.h>
#include <ciel/canvas.h>

/* Icons live once, in the kernel's shared atlas; each process keeps a small
 * cache of the few it is currently drawing. A window repaints in 64x64
 * tiles, so one icon is typically drawn several times per frame. When the
 * arena fills up it is simply emptied and refilled on demand. */
#define ICON_ARENA_WORDS (16u * 1024u / 4u)
#define ICON_SLOTS 24u

typedef struct {
    char name[CIEL_ICON_KEY_MAX];
    unsigned size, offset;
    bool missing;
} icon_slot_t;

static uint32_t arena[ICON_ARENA_WORDS];
static unsigned arena_used;
static icon_slot_t slots[ICON_SLOTS];
static unsigned slot_count;

static const icon_slot_t *icon_lookup(const char *name, unsigned size)
{
    for (unsigned i = 0; name[0] != '@' && i < slot_count; i++)
        if (slots[i].size == size && strcmp(slots[i].name, name) == 0)
            return &slots[i];
    if (strlen(name) >= sizeof(slots[0].name))
        return NULL;
    unsigned words = size * size;
    if (words > ICON_ARENA_WORDS)
        return NULL;
    if (slot_count == ICON_SLOTS || arena_used + words > ICON_ARENA_WORDS)
        slot_count = arena_used = 0;
    icon_slot_t *slot = &slots[slot_count++];
    ciel_strlcpy(slot->name, name, sizeof(slot->name));
    slot->size = size;
    slot->offset = arena_used;
    slot->missing = ciel_icon(name, size, arena + arena_used) != 0;
    if (!slot->missing)
        arena_used += words;
    return slot;
}

void ciel_canvas_icon_alpha(ciel_canvas_t *canvas, const char *name,
                            int x, int y, unsigned size, unsigned opacity)
{
    if (!canvas || !name || size < 1 || size > CIEL_ICON_MAX)
        return;
    if (x >= canvas->tx + canvas->width ||
        y >= canvas->ty + canvas->height ||
        x + (int)size <= canvas->tx ||
        y + (int)size <= canvas->ty)
        return;
    const icon_slot_t *slot = icon_lookup(name, size);
    if (!slot || slot->missing)
        return;
    const uint32_t *pixels = arena + slot->offset;
    ciel_canvas_image_alpha(canvas, x, y, size, size, pixels, size, size, opacity);
}

void ciel_canvas_icon(ciel_canvas_t *canvas, const char *name,
                       int x, int y, unsigned size)
{
    ciel_canvas_icon_alpha(canvas, name, x, y, size, 255);
}
