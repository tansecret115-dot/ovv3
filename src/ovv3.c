/*
 * ovv3 - Open Vegas Video 3 (seed implementation)
 *
 * A small, self-contained C program that reads the RIFF64 container used by
 * Sonic Foundry VEGAS Video 3.0 project files (.veg) and prints its chunk
 * tree and video-effect CLSIDs.
 *
 * This is an original, clean-room implementation written from the published
 * findings of the OVV3S reverse-engineering project. It contains no code from
 * the original VEGAS binaries.
 *
 * Build: see CMakeLists.txt / Makefile / build.sh / build.bat
 * License: not yet decided (see README).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define OVV3_VERSION "0.1.0"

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
/* GUID formatting (mixed-endian COM representation)                  */
/* ------------------------------------------------------------------ */

typedef struct {
    unsigned char b[16];
} guid_t;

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

/* Known GUIDs (all confirmed by the OVV3S analysis) */
static const guid_t GID_RIFF = {{
    0x72, 0x69, 0x66, 0x66, 0x2e, 0x91, 0xcf, 0x11,
    0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00
}}; /* "riff" + RIFF64 suffix */

static const guid_t GID_LIST = {{
    0x6c, 0x69, 0x73, 0x74, 0x2f, 0x91, 0xcf, 0x11,
    0xa5, 0xd6, 0x28, 0xdb, 0x04, 0xc1, 0x00, 0x00
}}; /* "list" + RIFF64 suffix */

static const guid_t GID_EFFECT_LIST = {{
    0xe4, 0xe4, 0xf0, 0x1a, 0x7f, 0x6e, 0xd2, 0x11,
    0x87, 0x05, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a
}}; /* {1AF0E4E4-6E7F-11D2-8705-00C04F8EDB8A} effect container */

static const guid_t GID_EFFECT_DATA = {{
    0xe6, 0xe4, 0xf0, 0x1a, 0x7f, 0x6e, 0xd2, 0x11,
    0x87, 0x05, 0x00, 0xc0, 0x4f, 0x8e, 0xdb, 0x8a
}}; /* {1AF0E4E6-6E7F-11D2-8705-00C04F8EDB8A} effect CLSID+params */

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
/* chunk tree                                                         */
/* ------------------------------------------------------------------ */

#define MAX_DEPTH 64

typedef struct {
    const unsigned char *data;
    size_t len;
    int effects_only;     /* if set, print only effect CLSIDs   */
    int effect_count;
} walk_ctx;

static void indent(int depth)
{
    int i;
    for (i = 0; i < depth; i++)
        fputs("  ", stdout);
}

/* Parse the content of a chunk container. base is the file offset of the
 * first content byte. */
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
            /* root: 16-byte form type precedes content */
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
                if (guid_eq(&lt, &GID_EFFECT_LIST)) {
                    /* scan children for effect data chunks */
                    walk(c, content_off + 16, content_len - 16, depth + 1);
                } else if (c->effects_only) {
                    /* descend only through lists/riffs when searching */
                    walk(c, content_off + 16, content_len - 16, depth + 1);
                } else {
                    walk(c, content_off + 16, content_len - 16, depth + 1);
                }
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
    c.effects_only = 0;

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

static void usage(void)
{
    printf("ovv3 %s - Open Vegas Video 3 (seed implementation)\n\n", OVV3_VERSION);
    printf("usage:\n");
    printf("  ovv3 dump <file.veg>      print the RIFF64 chunk tree\n");
    printf("  ovv3 effects <file.veg>   list video-effect CLSIDs\n");
    printf("  ovv3 version              print version\n");
    printf("  ovv3 help                 this text\n");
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
        if (argc < 3) {
            fprintf(stderr, "ovv3: dump requires a file path\n");
            return 1;
        }
        return cmd_dump(argv[2]);
    }
    if (strcmp(argv[1], "effects") == 0) {
        if (argc < 3) {
            fprintf(stderr, "ovv3: effects requires a file path\n");
            return 1;
        }
        return cmd_effects(argv[2]);
    }
    fprintf(stderr, "ovv3: unknown command '%s'\n", argv[1]);
    usage();
    return 1;
}
