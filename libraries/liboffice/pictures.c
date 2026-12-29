#include <office.h>
#include <stdlib.h>
#include <string.h>
#include <xml.h>
#include <zip.h>

enum { MAX_IMAGES = 16, MAX_BYTES = 384 * 1024 };
typedef struct {
    char path[192], id[64];
    int external;
} link_t;
typedef struct {
    char path[192];
    unsigned char *bytes;
    unsigned used;
} picture_t;
typedef struct {
    xml_parser_t xml;
    char scratch[4096];
    link_t links[MAX_IMAGES], current;
    picture_t images[MAX_IMAGES], *active;
    unsigned count, total, links_used;
    int relationships, seen;
} package_t;

static int attr(void *ctx, const char *key, const char *v, size_t n)
{
    package_t *p = ctx;
    link_t *link = &p->current;
    if (!strcmp(key, "Id") && n < sizeof(link->id))
        strcpy(link->id, v);
    else if (!strcmp(key, "Target") && n < sizeof(link->path)) {
        if (!strncmp(v, "/word/", 6)) v += 6;
        if (!strncmp(v, "media/", 6)) strcpy(link->path, v);
    } else if (!strcmp(key, "TargetMode") && strcmp(v, "Internal"))
        link->external = 1;
    return 0;
}

static int finish(void *ctx, const char *name)
{
    package_t *p = ctx;
    link_t *link = &p->current;
    if (!strcmp(name, "Relationship") && !link->external && *link->path && *link->id &&
        p->links_used < MAX_IMAGES)
        p->links[p->links_used++] = *link;
    *link = (link_t){0};
    return 0;
}

static int entry(void *ctx, const char *path, uint32_t size, int directory)
{
    package_t *p = ctx;
    p->active = NULL;
    p->relationships = !strcmp(path, "word/_rels/document.xml.rels");
    if (p->relationships) {
        if (p->seen) return -1;
        p->seen = 1;
    } else if (!directory && size && (!strncmp(path, "word/media/", 11) ||
               !strncmp(path, "Pictures/", 9)) && size <= MAX_BYTES - p->total &&
               p->count < MAX_IMAGES && strlen(path) < sizeof(p->images[0].path)) {
        picture_t *image = &p->images[p->count];
        image->bytes = malloc(size);
        if (image->bytes) {
            strcpy(image->path, path);
            p->count++;
            p->total += size;
            p->active = image;
        }
    }
    return 0;
}

static int data(void *ctx, const void *bytes, unsigned n)
{
    package_t *p = ctx;
    if (p->relationships)
        return xml_feed(&p->xml, bytes, n);
    if (p->active) {
        memcpy(p->active->bytes + p->active->used, bytes, n);
        p->active->used += n;
    }
    return 0;
}

int office_pictures(int fd, office_picture_fn picture, void *ctx)
{
    if (!picture) return -1;
    package_t *p = calloc(1, sizeof(*p));
    if (!p) return -1;
    xml_parser_init(&p->xml, (xml_handler_t){p, NULL, attr, finish, NULL},
                    p->scratch, sizeof(p->scratch));
    /* The relationship table can follow the media members in a DOCX. */
    int rc = zip_read(fd, 2048, 32 * 1024 * 1024, (archive_sink_t){p, entry, data}, NULL);
    if (!rc && p->seen) rc = xml_finish(&p->xml);
    for (unsigned i = 0; i < p->count; i++) {
        picture_t *img = &p->images[i];
        if (!rc && !strncmp(img->path, "Pictures/", 9))
            rc = picture(ctx, img->path, img->bytes, img->used);
        else if (!strncmp(img->path, "word/", 5))
            for (unsigned j = 0; !rc && j < p->links_used; j++)
                if (!strcmp(img->path + 5, p->links[j].path))
                    rc = picture(ctx, p->links[j].id, img->bytes, img->used);
        free(img->bytes);
    }
    free(p);
    return rc;
}
