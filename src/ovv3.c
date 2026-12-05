/*
 * ovv3 - Open Vegas Video 3 (seed implementation)
 *
 * Commands:
 *   ovv3 dump    <file.veg>     print the RIFF64 chunk tree
 *   ovv3 effects <file.veg>     list video-effect CLSIDs and parameter sizes
 *   ovv3 info    <file.veg>     project summary (tracks, events, media, effects)
 *   ovv3 render  <file.ovv3proj> -o <out.avi|dir>   render with the OVV3 engine
 *   ovv3 effects-list           list built-in engine effects
 *   ovv3 version
 *
 * This is an original, clean-room implementation written from the published
 * findings of the OVV3S reverse-engineering project. It contains no code from
 * the original VEGAS binaries.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "engine.h"

#define OVV3_VERSION "0.2.0"

/* ------------------------------------------------------------------ */
/* little-endian readers                                              */
/* ------------------------------------------------------------------ */

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const unsigned char *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

/* ------------------------------------------------------------------ */
/* GUIDs                                                              */
/* ------------------------------------------------------------------ */

typedef struct { unsigned char b[16]; } guid_t;

static void guid_str(const guid_t *g, char *out, size_t outsz)
{
    uint32_t a = rd32(g->b);
    uint32_t b = (uint32_t)g->b[4] | ((uint32_t)g->b[5] << 8);
    uint32_t c = (uint32_t)g->b[6] | ((uint32_t)g->b[7] << 8);
    snprintf(out, outsz,
             "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             a, b, c,
             g->b[8], g->b[9], g->b[10], g->b[11],
             g->b[12], g->b[13], g->b[14], g->b[15]);
}

static const guid_t GID_RIFF = {{
    0x72, 0x69, 0x66, 0x66, 0x2e, 0x91, 0xcf, 0x11,
    0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00
}};
static const guid_t GID_LIST = {{
    0x6c, 0x69, 0x73, 0x74, 0x2f, 0x91, 0xcf, 0x11,
    0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00
}};
static const guid_t GID_EFFECT_LIST = {{
    0xe4, 0xe4, 0xf0, 0x1a, 0x7f, 0x6e, 0xd2, 0x11,
    0x87, 0x05, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a
}};
static const guid_t GID_EFFECT_DATA = {{
    0xe6, 0xe4, 0xf0, 0x1a, 0x7f, 0x6e, 0xd2, 0x11,
    0x87, 0x05, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a
}};
/* list types used by the project object model (confirmed) */
static const guid_t GID_TRACK_LIST = {{
    0x48, 0x07, 0x6c, 0x4d, 0x16, 0x23, 0xd2, 0x11,
    0x86, 0xb0, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a
}};
static const guid_t GID_EVENT_LIST = {{
    0x49, 0x07, 0x6c, 0x4d, 0x16, 0x23, 0xd2, 0x11,
    0x86, 0xb0, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a
}};
static const guid_t GID_MEDIA_DATA = {{
    0x5d, 0x2d, 0x8f, 0xb2, 0x0f, 0x23, 0xd2, 0x11,
    0x86, 0xaf, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a
}};

static int guid_eq(const guid_t *a, const guid_t *b)
{
    return memcmp(a->b, b->b, 16) == 0;
}

/* ------------------------------------------------------------------ */
/* file loading                                                       */
/* ------------------------------------------------------------------ */

static unsigned char *load_file(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    long sz;
    unsigned char *buf;

    if (!f) {
        fprintf(stderr, "ovv3: cannot open '%s'\n", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        fprintf(stderr, "ovv3: cannot seek '%s'\n", path);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        fprintf(stderr, "ovv3: cannot size '%s'\n", path);
        return NULL;
    }
    rewind(f);
    buf = (unsigned char *)malloc((size_t)sz ? (size_t)sz : 1);
    if (!buf) {
        fclose(f);
        fprintf(stderr, "ovv3: out of memory\n");
        return NULL;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        fclose(f);
        free(buf);
        fprintf(stderr, "ovv3: short read on '%s'\n", path);
        return NULL;
    }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

/* ------------------------------------------------------------------ */
/* chunk tree dump                                                    */
/* ------------------------------------------------------------------ */

#define MAX_DEPTH 64

typedef struct {
    const unsigned char *data;
    size_t len;
    int effects_only;
    int effect_count;
} walk_ctx;

static void indent(int depth)
{
    int i;
    for (i = 0; i < depth; i++)
        fputs("  ", stdout);
}

static int walk(walk_ctx *c, size_t base, size_t len, int depth)
{
    size_t pos = 0;

    if (depth > MAX_DEPTH) {
        fprintf(stderr, "ovv3: chunk nesting too deep (corrupt file?)\n");
        return -1;
    }

    while (pos + 24 <= len) {
        guid_t id;
        uint64_t size;
        size_t content_off, content_len, next;
        int is_riff, is_list;

        memcpy(id.b, c->data + base + pos, 16);
        size = rd64(c->data + base + pos + 16);

        if (size < 24 || size > len - pos) {
            if (!c->effects_only) {
                indent(depth);
                printf("@%04zx: invalid chunk (size=%llu, remaining=%zu)\n",
                       base + pos, (unsigned long long)size, len - pos);
            }
            return -1;
        }

        is_riff = guid_eq(&id, &GID_RIFF);
        is_list = guid_eq(&id, &GID_LIST);
        content_off = base + pos + 24;
        content_len = (size_t)size - 24;

        if (is_riff) {
            if (content_len >= 16) {
                guid_t form;
                char gs[64];
                memcpy(form.b, c->data + content_off, 16);
                guid_str(&form, gs, sizeof(gs));
                if (!c->effects_only) {
                    indent(depth);
                    printf("@%04zx RIFF size=%llu form=%s\n",
                           base + pos, (unsigned long long)size, gs);
                }
                walk(c, content_off + 16, content_len - 16, depth + 1);
            }
        } else if (is_list) {
            guid_t lt;
            if (content_len >= 16) {
                char gs[64];
                memcpy(lt.b, c->data + content_off, 16);
                guid_str(&lt, gs, sizeof(gs));
                if (!c->effects_only) {
                    indent(depth);
                    printf("@%04zx LIST(%s) size=%llu\n",
                           base + pos, gs, (unsigned long long)size);
                }
                (void)GID_EFFECT_LIST;
                walk(c, content_off + 16, content_len - 16, depth + 1);
            }
        } else {
            if (guid_eq(&id, &GID_EFFECT_DATA)) {
                char gs[64];
                uint32_t declared;
                size_t plen;
                guid_t clsid;
                if (content_len >= 20) {
                    declared = rd32(c->data + content_off);
                    memcpy(clsid.b, c->data + content_off + 4, 16);
                    guid_str(&clsid, gs, sizeof(gs));
                    plen = content_len - 20;
                    indent(depth);
                    printf("effect @%04zx clsid=%s declared=%u params=%zu bytes\n",
                           base + pos, gs, declared, plen);
                    c->effect_count++;
                }
            } else if (!c->effects_only) {
                char gs[64];
                guid_str(&id, gs, sizeof(gs));
                indent(depth);
                printf("@%04zx %s size=%llu\n",
                       base + pos, gs, (unsigned long long)size);
            }
        }

        next = pos + (size_t)size;
        if (next % 8)
            next += 8 - (next % 8);
        pos = next;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* info: project summary                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    int tracks, events, effects;
    int media_refs;
} info_counts;

static void utf16_to_ascii(const unsigned char *p, size_t bytes, char *out, size_t outsz)
{
    size_t i, n = 0;
    for (i = 0; i + 1 < bytes && n + 1 < outsz; i += 2) {
        unsigned char c = p[i];
        if (c >= 32 && c < 127)
            out[n++] = (char)c;
        else if (c == 0)
            break;
    }
    out[n] = '\0';
}

/* Find the first Windows drive path ("X:\\...") stored as UTF-16LE
 * anywhere inside a media chunk. */
static int extract_utf16_path(const unsigned char *p, size_t bytes, char *out, size_t outsz)
{
    size_t i;
    for (i = 0; i + 6 < bytes; i++) {
        if (p[i] >= 'A' && p[i] <= 'Z' &&
            p[i + 1] == 0 && p[i + 2] == ':' && p[i + 3] == 0 &&
            (p[i + 4] == '\\' || p[i + 4] == '/') && p[i + 5] == 0) {
            utf16_to_ascii(p + i, bytes - i, out, outsz);
            return out[0] ? 1 : 0;
        }
    }
    return 0;
}

static void info_walk(const unsigned char *data, size_t base, size_t len, info_counts *ic, int depth)
{
    size_t pos = 0;
    if (depth > MAX_DEPTH)
        return;
    while (pos + 24 <= len) {
        guid_t id, lt;
        uint64_t size;
        size_t content_off, content_len, next;
        int is_riff, is_list;

        memcpy(id.b, data + base + pos, 16);
        size = rd64(data + base + pos + 16);
        if (size < 24 || size > len - pos)
            return;
        is_riff = guid_eq(&id, &GID_RIFF);
        is_list = guid_eq(&id, &GID_LIST);
        content_off = base + pos + 24;
        content_len = (size_t)size - 24;

        if (is_riff && content_len >= 16) {
            info_walk(data, content_off + 16, content_len - 16, ic, depth + 1);
        } else if (is_list && content_len >= 16) {
            memcpy(lt.b, data + content_off, 16);
            if (guid_eq(&lt, &GID_TRACK_LIST))
                ic->tracks++;
            else if (guid_eq(&lt, &GID_EVENT_LIST))
                ic->events++;
            info_walk(data, content_off + 16, content_len - 16, ic, depth + 1);
        } else if (!is_riff && !is_list) {
            if (guid_eq(&id, &GID_EFFECT_DATA)) {
                ic->effects++;
            } else if (guid_eq(&id, &GID_MEDIA_DATA)) {
                char text[512];
                if (extract_utf16_path(data + content_off, content_len, text, sizeof(text))) {
                    printf("  media: %s\n", text);
                    ic->media_refs++;
                }
            }
            /* recurse not needed for leaf chunks */
        }
        next = pos + (size_t)size;
        if (next % 8)
            next += 8 - (next % 8);
        pos = next;
    }
}

static int cmd_info(const char *path)
{
    size_t len = 0;
    unsigned char *buf = load_file(path, &len);
    info_counts ic;
    guid_t form;
    char gs[64];

    if (!buf)
        return 1;
    if (len < 40) {
        fprintf(stderr, "ovv3: '%s' is too small to be a RIFF64 file\n", path);
        free(buf);
        return 1;
    }
    memset(&ic, 0, sizeof(ic));
    memcpy(form.b, buf + 24, 16);
    guid_str(&form, gs, sizeof(gs));
    printf("ovv3 project info\n");
    printf("  file:   %s (%zu bytes)\n", path, len);
    printf("  form:   %s\n", gs);
    info_walk(buf, 0, len, &ic, 0);
    printf("  tracks: %d\n", ic.tracks);
    printf("  events: %d\n", ic.events);
    printf("  effects: %d\n", ic.effects);
    printf("  media refs: %d\n", ic.media_refs);
    printf("\nnote: event timing, keyframes and effect parameter semantics are not\n");
    printf("      yet decoded, so 'render' cannot import .veg files directly.\n");
    free(buf);
    return 0;
}

/* ------------------------------------------------------------------ */
/* commands                                                           */
/* ------------------------------------------------------------------ */

static int cmd_dump(const char *path)
{
    size_t len = 0;
    unsigned char *buf = load_file(path, &len);
    walk_ctx c;

    if (!buf)
        return 1;
    if (len < 40) {
        fprintf(stderr, "ovv3: '%s' is too small to be a RIFF64 file\n", path);
        free(buf);
        return 1;
    }
    memset(&c, 0, sizeof(c));
    c.data = buf;
    c.len = len;
    printf("file: %s (%zu bytes)\n", path, len);
    walk(&c, 0, len, 0);
    free(buf);
    return 0;
}

static int cmd_effects(const char *path)
{
    size_t len = 0;
    unsigned char *buf = load_file(path, &len);
    walk_ctx c;

    if (!buf)
        return 1;
    if (len < 40) {
        fprintf(stderr, "ovv3: '%s' is too small to be a RIFF64 file\n", path);
        free(buf);
        return 1;
    }
    memset(&c, 0, sizeof(c));
    c.data = buf;
    c.len = len;
    c.effects_only = 1;
    walk(&c, 0, len, 0);
    printf("effects found: %d\n", c.effect_count);
    free(buf);
    return 0;
}

static int cmd_render(int argc, char **argv)
{
    const char *proj = NULL;
    const char *out_avi = NULL;
    const char *out_dir = NULL;
    int i;
    ovv3_project pr;

    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            const char *out = argv[++i];
            size_t l = strlen(out);
            if (l > 4 && strcmp(out + l - 4, ".avi") == 0)
                out_avi = out;
            else
                out_dir = out;
        } else if (!proj) {
            proj = argv[i];
        } else {
            fprintf(stderr, "ovv3: unexpected argument '%s'\n", argv[i]);
            return 1;
        }
    }
    if (!proj || (!out_avi && !out_dir)) {
        fprintf(stderr, "usage: ovv3 render <file.ovv3proj> -o <out.avi|outdir>\n");
        return 1;
    }
    if (out_dir) {
        char cmd[1200];
        /* create the output directory (portable enough for the seed) */
        snprintf(cmd, sizeof(cmd), "mkdir -p \"%s\"", out_dir);
        if (system(cmd) != 0) {
            fprintf(stderr, "ovv3: cannot create output directory '%s'\n", out_dir);
            return 1;
        }
    }

    if (ovv3_project_load(&pr, proj) != 0)
        return 1;

    printf("ovv3 render\n");
    printf("  project:  %s\n", proj);
    printf("  size:     %dx%d @ %d fps, %.3fs (%d frames)\n",
           pr.width, pr.height, pr.fps, pr.duration,
           (int)(pr.duration * pr.fps + 0.5));
    printf("  layers:   %d\n", pr.nlayers);
    printf("  output:   %s\n", out_avi ? out_avi : out_dir);

    if (ovv3_render(&pr, out_dir, out_avi) != 0) {
        ovv3_project_free(&pr);
        return 1;
    }
    ovv3_project_free(&pr);
    printf("done.\n");
    return 0;
}

static void usage(void)
{
    printf("ovv3 %s - Open Vegas Video 3 (seed implementation)\n\n", OVV3_VERSION);
    printf("usage:\n");
    printf("  ovv3 dump    <file.veg>       print the RIFF64 chunk tree\n");
    printf("  ovv3 effects <file.veg>       list video-effect CLSIDs\n");
    printf("  ovv3 info    <file.veg>       project summary\n");
    printf("  ovv3 render  <p.ovv3proj> -o <out.avi|dir>\n");
    printf("  ovv3 effects-list             list built-in engine effects\n");
    printf("  ovv3 version | help\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 1;
    }
    if (strcmp(argv[1], "version") == 0 || strcmp(argv[1], "--version") == 0) {
        printf("ovv3 %s\n", OVV3_VERSION);
        return 0;
    }
    if (strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0) {
        usage();
        return 0;
    }
    if (strcmp(argv[1], "dump") == 0) {
        if (argc < 3) { fprintf(stderr, "ovv3: dump requires a file path\n"); return 1; }
        return cmd_dump(argv[2]);
    }
    if (strcmp(argv[1], "effects") == 0) {
        if (argc < 3) { fprintf(stderr, "ovv3: effects requires a file path\n"); return 1; }
        return cmd_effects(argv[2]);
    }
    if (strcmp(argv[1], "info") == 0) {
        if (argc < 3) { fprintf(stderr, "ovv3: info requires a file path\n"); return 1; }
        return cmd_info(argv[2]);
    }
    if (strcmp(argv[1], "render") == 0)
        return cmd_render(argc - 2, argv + 2);
    if (strcmp(argv[1], "effects-list") == 0) {
        ovv3_effect_list();
        return 0;
    }
    fprintf(stderr, "ovv3: unknown command '%s'\n", argv[1]);
    usage();
    return 1;
}
