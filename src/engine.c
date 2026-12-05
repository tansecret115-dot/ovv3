/*
 * OVV3 engine implementation.
 * See engine.h for the design notes and the honest scope statement.
 */
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include "engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#if defined(_MSC_VER)
#define strtok_r strtok_s
#endif

/* ================================================================== */
/* images                                                             */
/* ================================================================== */

int ovv3_image_alloc(ovv3_image *img, int w, int h)
{
    if (w <= 0 || h <= 0)
        return -1;
    img->w = w;
    img->h = h;
    img->ch = 3;
    img->data = (unsigned char *)calloc((size_t)w * (size_t)h * 3, 1);
    return img->data ? 0 : -1;
}

void ovv3_image_free(ovv3_image *img)
{
    if (!img)
        return;
    free(img->data);
    img->data = NULL;
    img->w = img->h = 0;
}

void ovv3_image_fill(ovv3_image *img, int r, int g, int b)
{
    size_t i, n;
    if (!img || !img->data)
        return;
    n = (size_t)img->w * (size_t)img->h;
    for (i = 0; i < n; i++) {
        img->data[i * 3 + 0] = (unsigned char)r;
        img->data[i * 3 + 1] = (unsigned char)g;
        img->data[i * 3 + 2] = (unsigned char)b;
    }
}

static int ppm_token(FILE *f, char *buf, int bufsz)
{
    int c;
    int n = 0;
    /* skip whitespace and comments */
    for (;;) {
        c = fgetc(f);
        if (c == '#') {
            while (c != '\n' && c != EOF)
                c = fgetc(f);
            continue;
        }
        if (c == EOF)
            return -1;
        if (c > ' ')
            break;
    }
    while (c != EOF && c > ' ') {
        if (n < bufsz - 1)
            buf[n++] = (char)c;
        c = fgetc(f);
    }
    buf[n] = '\0';
    return n ? 0 : -1;
}

int ovv3_image_load_ppm(ovv3_image *img, const char *path)
{
    FILE *f = fopen(path, "rb");
    char tok[64];
    int w, h, maxv;
    size_t n;
    if (!f) {
        fprintf(stderr, "ovv3: cannot open image '%s'\n", path);
        return -1;
    }
    if (ppm_token(f, tok, sizeof(tok)) != 0 || strcmp(tok, "P6") != 0) {
        fprintf(stderr, "ovv3: '%s' is not a binary PPM (P6)\n", path);
        fclose(f);
        return -1;
    }
    if (ppm_token(f, tok, sizeof(tok)) != 0) { fclose(f); return -1; }
    w = atoi(tok);
    if (ppm_token(f, tok, sizeof(tok)) != 0) { fclose(f); return -1; }
    h = atoi(tok);
    if (ppm_token(f, tok, sizeof(tok)) != 0) { fclose(f); return -1; }
    maxv = atoi(tok);
    if (w <= 0 || h <= 0 || maxv != 255) {
        fprintf(stderr, "ovv3: unsupported PPM header in '%s'\n", path);
        fclose(f);
        return -1;
    }
    if (ovv3_image_alloc(img, w, h) != 0) { fclose(f); return -1; }
    n = (size_t)w * (size_t)h * 3;
    if (fread(img->data, 1, n, f) != n) {
        fprintf(stderr, "ovv3: truncated PPM '%s'\n", path);
        fclose(f);
        ovv3_image_free(img);
        return -1;
    }
    fclose(f);
    return 0;
}

int ovv3_image_save_ppm(const ovv3_image *img, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "ovv3: cannot write '%s'\n", path);
        return -1;
    }
    fprintf(f, "P6\n%d %d\n255\n", img->w, img->h);
    if (fwrite(img->data, 1, (size_t)img->w * img->h * 3, f) != (size_t)img->w * img->h * 3) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

void ovv3_image_blit(ovv3_image *dst, const ovv3_image *src, int x, int y)
{
    int j, i;
    for (j = 0; j < src->h; j++) {
        int dy = y + j;
        if (dy < 0 || dy >= dst->h)
            continue;
        for (i = 0; i < src->w; i++) {
            int dx = x + i;
            unsigned char *d, *s;
            if (dx < 0 || dx >= dst->w)
                continue;
            d = dst->data + ((size_t)dy * dst->w + dx) * 3;
            s = src->data + ((size_t)j * src->w + i) * 3;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
    }
}

/* nearest-neighbour scale-to-fit (letterbox-free, simple) */
void ovv3_image_blit_scaled(ovv3_image *dst, const ovv3_image *src)
{
    int x, y;
    if (src->w <= 0 || src->h <= 0)
        return;
    for (y = 0; y < dst->h; y++) {
        int sy = (int)((long)y * src->h / dst->h);
        for (x = 0; x < dst->w; x++) {
            int sx = (int)((long)x * src->w / dst->w);
            unsigned char *d = dst->data + ((size_t)y * dst->w + x) * 3;
            const unsigned char *s = src->data + ((size_t)sy * src->w + sx) * 3;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
        }
    }
}

/* built-in test patterns for pattern layers */
static int make_pattern(ovv3_image *img, int w, int h, const char *name)
{
    int x, y;
    if (ovv3_image_alloc(img, w, h) != 0)
        return -1;
    if (strcmp(name, "checker") == 0) {
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                int on = (((x / 16) + (y / 16)) & 1);
                unsigned char *d = img->data + ((size_t)y * w + x) * 3;
                d[0] = on ? 230 : 20; d[1] = on ? 230 : 20; d[2] = on ? 230 : 20;
            }
    } else if (strcmp(name, "gradient") == 0) {
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                unsigned char *d = img->data + ((size_t)y * w + x) * 3;
                d[0] = (unsigned char)(255.0 * x / (w > 1 ? w - 1 : 1));
                d[1] = (unsigned char)(255.0 * y / (h > 1 ? h - 1 : 1));
                d[2] = 128;
            }
    } else if (strcmp(name, "bars") == 0) {
        static const unsigned char bars[8][3] = {
            {255,255,255},{255,255,0},{0,255,255},{0,255,0},
            {255,0,255},{255,0,0},{0,0,255},{0,0,0}
        };
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                int b = (x * 8) / (w > 0 ? w : 1);
                if (b > 7) b = 7;
                memcpy(img->data + ((size_t)y * w + x) * 3, bars[b], 3);
            }
    } else {
        ovv3_image_free(img);
        return -1;
    }
    return 0;
}

/* ================================================================== */
/* keyframes                                                          */
/* ================================================================== */

void ovv3_param_init(ovv3_param *p, double def)
{
    memset(p, 0, sizeof(*p));
    p->def = def;
}

int ovv3_param_add(ovv3_param *p, double t, double v, int interp)
{
    int i;
    if (p->n >= OVV3_KF_MAX)
        return -1;
    /* keep sorted by time */
    i = p->n;
    while (i > 0 && p->k[i - 1].t > t) {
        p->k[i] = p->k[i - 1];
        i--;
    }
    p->k[i].t = t;
    p->k[i].v = v;
    p->k[i].interp = interp;
    p->n++;
    return 0;
}

double ovv3_param_eval(const ovv3_param *p, double t)
{
    int i;
    const ovv3_key *a, *b;
    double u;

    if (p->n == 0)
        return p->def;
    if (t <= p->k[0].t)
        return p->k[0].v;
    if (t >= p->k[p->n - 1].t)
        return p->k[p->n - 1].v;

    for (i = 0; i + 1 < p->n; i++) {
        if (t >= p->k[i].t && t <= p->k[i + 1].t) {
            a = &p->k[i];
            b = &p->k[i + 1];
            if (b->t == a->t)
                return b->v;
            u = (t - a->t) / (b->t - a->t);
            switch (a->interp) {
            case OVV3_INTERP_HOLD:
                return a->v;
            case OVV3_INTERP_SMOOTH: {
                /* Catmull-Rom through the key values (clamped ends). */
                double p0 = (i > 0) ? p->k[i - 1].v : a->v;
                double p1 = a->v;
                double p2 = b->v;
                double p3 = (i + 2 < p->n) ? p->k[i + 2].v : b->v;
                double u2 = u * u, u3 = u2 * u;
                return 0.5 * ((2.0 * p1) +
                              (-p0 + p2) * u +
                              (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * u2 +
                              (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * u3);
            }
            case OVV3_INTERP_LINEAR:
            default:
                return a->v + (b->v - a->v) * u;
            }
        }
    }
    return p->k[p->n - 1].v;
}

/* ================================================================== */
/* effects (clean-room OVV3 implementations)                          */
/* ================================================================== */

static unsigned char clamp8(double v)
{
    if (v < 0.0) return 0;
    if (v > 255.0) return 255;
    return (unsigned char)(v + 0.5);
}

static void eff_invert(ovv3_image *img, const ovv3_param *p, int np, double t)
{
    size_t i, n = (size_t)img->w * img->h * 3;
    (void)p; (void)np; (void)t;
    for (i = 0; i < n; i++)
        img->data[i] = (unsigned char)(255 - img->data[i]);
}

static void eff_grayscale(ovv3_image *img, const ovv3_param *p, int np, double t)
{
    size_t i, n = (size_t)img->w * img->h;
    (void)p; (void)np; (void)t;
    for (i = 0; i < n; i++) {
        unsigned char *px = img->data + i * 3;
        unsigned char y = clamp8(0.299 * px[0] + 0.587 * px[1] + 0.114 * px[2]);
        px[0] = px[1] = px[2] = y;
    }
}

static void eff_mirror(ovv3_image *img, const ovv3_param *p, int np, double t)
{
    int x, y;
    int axis = (np > 0) ? (int)(ovv3_param_eval(&p[0], t) + 0.5) : 0;
    if (axis == 1) {
        for (y = 0; y < img->h / 2; y++) {
            unsigned char *a = img->data + (size_t)y * img->w * 3;
            unsigned char *b = img->data + (size_t)(img->h - 1 - y) * img->w * 3;
            for (x = 0; x < img->w * 3; x++) {
                unsigned char tmp = a[x]; a[x] = b[x]; b[x] = tmp;
            }
        }
    } else {
        for (y = 0; y < img->h; y++) {
            unsigned char *row = img->data + (size_t)y * img->w * 3;
            for (x = 0; x < img->w / 2; x++) {
                unsigned char *a = row + x * 3;
                unsigned char *b = row + (img->w - 1 - x) * 3;
                unsigned char t0 = a[0], t1 = a[1], t2 = a[2];
                a[0] = b[0]; a[1] = b[1]; a[2] = b[2];
                b[0] = t0; b[1] = t1; b[2] = t2;
            }
        }
    }
}

/* bilinear sample with clamp */
static void sample_bilinear(const ovv3_image *img, double x, double y, unsigned char out[3])
{
    int x0 = (int)floor(x), y0 = (int)floor(y);
    int x1 = x0 + 1, y1 = y0 + 1;
    double fx = x - x0, fy = y - y0;
    int i, c;
    double acc[3] = {0, 0, 0};
    const int xs[2] = {x0, x1};
    const int ys[2] = {y0, y1};
    const double ws[2] = {1.0 - fx, fx};
    const double wy[2] = {1.0 - fy, fy};

    for (i = 0; i < 2; i++) {
        int yy = ys[i];
        int j;
        if (yy < 0) yy = 0;
        if (yy >= img->h) yy = img->h - 1;
        for (j = 0; j < 2; j++) {
            int xx = xs[j];
            const unsigned char *px;
            double wgt = ws[j] * wy[i];
            if (xx < 0) xx = 0;
            if (xx >= img->w) xx = img->w - 1;
            px = img->data + ((size_t)yy * img->w + xx) * 3;
            for (c = 0; c < 3; c++)
                acc[c] += px[c] * wgt;
        }
    }
    out[0] = clamp8(acc[0]);
    out[1] = clamp8(acc[1]);
    out[2] = clamp8(acc[2]);
}

static void eff_swirl(ovv3_image *img, const ovv3_param *p, int np, double t)
{
    ovv3_image src;
    double angle = (np > 0) ? ovv3_param_eval(&p[0], t) : 0.0;
    double rad = angle * M_PI / 180.0;
    double cx = (img->w - 1) / 2.0, cy = (img->h - 1) / 2.0;
    double radius = (cx < cy ? cx : cy) + 1.0;
    int x, y;

    if (ovv3_image_alloc(&src, img->w, img->h) != 0)
        return;
    memcpy(src.data, img->data, (size_t)img->w * img->h * 3);

    for (y = 0; y < img->h; y++) {
        for (x = 0; x < img->w; x++) {
            double dx = x - cx, dy = y - cy;
            double r = sqrt(dx * dx + dy * dy);
            if (r < radius) {
                double k = 1.0 - r / radius;
                double a = rad * k;
                double sa = sin(a), ca = cos(a);
                double sx = cx + dx * ca - dy * sa;
                double sy = cy + dx * sa + dy * ca;
                unsigned char px[3];
                sample_bilinear(&src, sx, sy, px);
                memcpy(img->data + ((size_t)y * img->w + x) * 3, px, 3);
            }
        }
    }
    ovv3_image_free(&src);
}

static void eff_wave(ovv3_image *img, const ovv3_param *p, int np, double t)
{
    ovv3_image src;
    double amp = (np > 0) ? ovv3_param_eval(&p[0], t) : 8.0;
    double wl  = (np > 1) ? ovv3_param_eval(&p[1], t) : 32.0;
    int x, y;

    if (wl < 1.0) wl = 1.0;
    if (ovv3_image_alloc(&src, img->w, img->h) != 0)
        return;
    memcpy(src.data, img->data, (size_t)img->w * img->h * 3);

    for (y = 0; y < img->h; y++) {
        for (x = 0; x < img->w; x++) {
            double phase = 2.0 * M_PI * (x / wl);
            int sy = y + (int)(amp * sin(phase));
            if (sy < 0) sy = 0;
            if (sy >= img->h) sy = img->h - 1;
            memcpy(img->data + ((size_t)y * img->w + x) * 3,
                   src.data + ((size_t)sy * img->w + x) * 3, 3);
        }
    }
    ovv3_image_free(&src);
}

static void eff_blur(ovv3_image *img, const ovv3_param *p, int np, double t)
{
    int radius = (np > 0) ? (int)(ovv3_param_eval(&p[0], t) + 0.5) : 1;
    ovv3_image src;
    int x, y;

    if (radius <= 0)
        return;
    if (radius > 32)
        radius = 32;
    if (ovv3_image_alloc(&src, img->w, img->h) != 0)
        return;
    memcpy(src.data, img->data, (size_t)img->w * img->h * 3);

    for (y = 0; y < img->h; y++) {
        for (x = 0; x < img->w; x++) {
            int kx, ky, cnt = 0;
            long acc[3] = {0, 0, 0};
            for (ky = -radius; ky <= radius; ky++) {
                int yy = y + ky;
                if (yy < 0 || yy >= img->h) continue;
                for (kx = -radius; kx <= radius; kx++) {
                    int xx = x + kx;
                    const unsigned char *px;
                    if (xx < 0 || xx >= img->w) continue;
                    px = src.data + ((size_t)yy * img->w + xx) * 3;
                    acc[0] += px[0]; acc[1] += px[1]; acc[2] += px[2];
                    cnt++;
                }
            }
            if (cnt) {
                unsigned char *d = img->data + ((size_t)y * img->w + x) * 3;
                d[0] = clamp8((double)acc[0] / cnt);
                d[1] = clamp8((double)acc[1] / cnt);
                d[2] = clamp8((double)acc[2] / cnt);
            }
        }
    }
    ovv3_image_free(&src);
}

static const ovv3_effect_desc EFFECTS[] = {
    { "invert",    { NULL }, eff_invert, },
    { "grayscale", { NULL }, eff_grayscale, },
    { "mirror",    { "axis", NULL }, eff_mirror, },
    { "swirl",     { "angle", NULL }, eff_swirl, },
    { "wave",      { "amp", "wavelength", NULL }, eff_wave, },
    { "blur",      { "radius", NULL }, eff_blur, },
};

const ovv3_effect_desc *ovv3_effect_find(const char *name)
{
    size_t i;
    for (i = 0; i < sizeof(EFFECTS) / sizeof(EFFECTS[0]); i++) {
        if (strcmp(EFFECTS[i].name, name) == 0)
            return &EFFECTS[i];
    }
    return NULL;
}

void ovv3_effect_list(void)
{
    size_t i;
    printf("effects:\n");
    for (i = 0; i < sizeof(EFFECTS) / sizeof(EFFECTS[0]); i++)
        printf("  %s\n", EFFECTS[i].name);
}

/* ================================================================== */
/* project parsing (.ovv3proj)                                        */
/* ================================================================== */

static char *trim(char *s)
{
    char *end;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    if (*s == '\0')
        return s;
    end = s + strlen(s) - 1;
    while (end > s && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n'))
        *end-- = '\0';
    return s;
}

static int parse_param_value(const char *val, int interp, ovv3_param *out)
{
    /* Accept "v" or "v1@t1,v2@t2,..." */
    char buf[512];
    char *tok, *save = NULL;

    snprintf(buf, sizeof(buf), "%s", val);
    tok = strtok_r(buf, ",", &save);
    if (!tok)
        return -1;
    while (tok) {
        char *at = strchr(tok, '@');
        if (at) {
            *at = '\0';
            if (ovv3_param_add(out, atof(at + 1), atof(tok), interp) != 0)
                return -1;
        } else {
            out->def = atof(tok);
        }
        tok = strtok_r(NULL, ",", &save);
    }
    return 0;
}

int ovv3_project_load(ovv3_project *pr, const char *path)
{
    FILE *f;
    char line[1024];
    ovv3_layer *cur = NULL;
    int lnum = 0;

    memset(pr, 0, sizeof(*pr));
    pr->fps = 25;
    pr->duration = 1.0;
    pr->width = pr->height = 0;

    f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "ovv3: cannot open project '%s'\n", path);
        return -1;
    }

    while (fgets(line, sizeof(line), f)) {
        char *s, *cmd, *rest, *save = NULL;
        lnum++;

        s = line;
        {
            char *hash = strchr(s, '#');
            if (hash)
                *hash = '\0';
        }
        s = trim(s);
        if (*s == '\0')
            continue;

        cmd = strtok_r(s, " \t", &save);
        rest = save;
        if (!cmd)
            continue;

        if (strcmp(cmd, "size") == 0) {
            int w = 0, h = 0;
            if (rest && sscanf(rest, "%d %d", &w, &h) == 2) {
                pr->width = w; pr->height = h;
            }
        } else if (strcmp(cmd, "fps") == 0) {
            if (rest)
                pr->fps = atoi(rest);
            if (pr->fps <= 0) pr->fps = 1;
        } else if (strcmp(cmd, "duration") == 0) {
            if (rest)
                pr->duration = atof(rest);
        } else if (strcmp(cmd, "layer") == 0) {
            char *tok, *kv_save = NULL;
            if (pr->nlayers >= OVV3_LAYER_MAX) {
                fprintf(stderr, "ovv3: too many layers (max %d)\n", OVV3_LAYER_MAX);
                fclose(f);
                return -1;
            }
            cur = &pr->layers[pr->nlayers++];
            memset(cur, 0, sizeof(*cur));
            cur->r = 255; cur->g = 0; cur->b = 0;
            cur->end = 1e9;
            tok = strtok_r(rest, " \t", &kv_save);
            while (tok) {
                char *eq = strchr(tok, '=');
                if (eq) {
                    *eq = '\0';
                    if (strcmp(tok, "type") == 0) {
                        cur->is_color = (strcmp(eq + 1, "color") == 0);
                    } else if (strcmp(tok, "r") == 0) {
                        cur->r = atoi(eq + 1);
                    } else if (strcmp(tok, "g") == 0) {
                        cur->g = atoi(eq + 1);
                    } else if (strcmp(tok, "b") == 0) {
                        cur->b = atoi(eq + 1);
                    } else if (strcmp(tok, "start") == 0) {
                        cur->start = atof(eq + 1);
                    } else if (strcmp(tok, "end") == 0) {
                        cur->end = atof(eq + 1);
                    } else if (strcmp(tok, "file") == 0) {
                        if (ovv3_image_load_ppm(&cur->img, eq + 1) == 0)
                            cur->is_color = 0;
                        else
                            fprintf(stderr, "ovv3: %s:%d: cannot load image\n", path, lnum);
                    } else if (strcmp(tok, "pattern") == 0) {
                        if (pr->width > 0 && pr->height > 0 &&
                            make_pattern(&cur->img, pr->width, pr->height, eq + 1) == 0) {
                            cur->is_color = 0;
                        } else {
                            fprintf(stderr, "ovv3: %s:%d: pattern '%s' requires 'size' first\n",
                                    path, lnum, eq + 1);
                        }
                    } else {
                        fprintf(stderr, "ovv3: %s:%d: unknown layer option '%s'\n", path, lnum, tok);
                    }
                }
                tok = strtok_r(NULL, " \t", &kv_save);
            }
        } else if (strcmp(cmd, "effect") == 0) {
            char *name, *arg_save = NULL, *tok;
            const ovv3_effect_desc *desc;
            if (!cur) {
                fprintf(stderr, "ovv3: %s:%d: effect outside a layer\n", path, lnum);
                continue;
            }
            name = strtok_r(rest, " \t", &arg_save);
            if (!name)
                continue;
            desc = ovv3_effect_find(name);
            if (!desc) {
                fprintf(stderr, "ovv3: %s:%d: unknown effect '%s'\n", path, lnum, name);
                continue;
            }
            if (cur->neffects >= OVV3_LAYER_EFFECTS_MAX) {
                fprintf(stderr, "ovv3: %s:%d: too many effects\n", path, lnum);
                continue;
            }
            {
                int idx = cur->neffects;
                int interp = OVV3_INTERP_LINEAR;
                int i;
                cur->effects[idx] = desc;
                for (i = 0; i < OVV3_EFFECT_MAX_PARAMS; i++)
                    ovv3_param_init(&cur->params[idx][i], 0.0);
                cur->nparams[idx] = 0;

                tok = strtok_r(NULL, " \t", &arg_save);
                while (tok) {
                    char *eq = strchr(tok, '=');
                    if (eq) {
                        *eq = '\0';
                        for (i = 0; desc->params[i]; i++) {
                            if (strcmp(desc->params[i], tok) == 0)
                                break;
                        }
                        if (desc->params[i]) {
                            parse_param_value(eq + 1, interp, &cur->params[idx][i]);
                            if (i + 1 > cur->nparams[idx])
                                cur->nparams[idx] = i + 1;
                        } else {
                            fprintf(stderr, "ovv3: %s:%d: unknown parameter '%s' for effect '%s'\n",
                                    path, lnum, tok, name);
                        }
                    } else if (strcmp(tok, "hold") == 0) {
                        interp = OVV3_INTERP_HOLD;
                    } else if (strcmp(tok, "smooth") == 0) {
                        interp = OVV3_INTERP_SMOOTH;
                    } else {
                        fprintf(stderr, "ovv3: %s:%d: unrecognised token '%s'\n", path, lnum, tok);
                    }
                    tok = strtok_r(NULL, " \t", &arg_save);
                }
                cur->neffects++;
            }
        } else {
            fprintf(stderr, "ovv3: %s:%d: unknown directive '%s'\n", path, lnum, cmd);
        }
    }
    fclose(f);

    if (pr->width <= 0 || pr->height <= 0) {
        fprintf(stderr, "ovv3: project must define 'size W H'\n");
        return -1;
    }
    if (pr->nlayers == 0) {
        fprintf(stderr, "ovv3: project has no layers\n");
        return -1;
    }
    return 0;
}

void ovv3_project_free(ovv3_project *pr)
{
    int i;
    for (i = 0; i < pr->nlayers; i++) {
        if (!pr->layers[i].is_color)
            ovv3_image_free(&pr->layers[i].img);
    }
    pr->nlayers = 0;
}

/* ================================================================== */
/* uncompressed AVI writer                                            */
/* ================================================================== */

struct ovv3_avi {
    FILE *f;
    int w, h, fps;
    long riff_size_pos;
    long movi_size_pos;
    long movi_start;
    long idx_count;
    long *idx_offsets;
    long *idx_sizes;
    long idx_cap;
};

static void wr32(FILE *f, unsigned long v)
{
    fputc((int)(v & 0xff), f);
    fputc((int)((v >> 8) & 0xff), f);
    fputc((int)((v >> 16) & 0xff), f);
    fputc((int)((v >> 24) & 0xff), f);
}

static void wr16(FILE *f, unsigned v)
{
    fputc((int)(v & 0xff), f);
    fputc((int)((v >> 8) & 0xff), f);
}

static void wrcc(FILE *f, const char *cc)
{
    fwrite(cc, 1, 4, f);
}

static void patch32(FILE *f, long pos, unsigned long v)
{
    long cur = ftell(f);
    fseek(f, pos, SEEK_SET);
    wr32(f, v);
    fseek(f, cur, SEEK_SET);
}

ovv3_avi *ovv3_avi_open(const char *path, int w, int h, int fps)
{
    ovv3_avi *a;
    long hdrl_size_pos, strl_size_pos;
    int i;

    if (w <= 0 || h <= 0 || fps <= 0)
        return NULL;
    a = (ovv3_avi *)calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    a->f = fopen(path, "wb");
    if (!a->f) {
        free(a);
        return NULL;
    }
    a->w = w; a->h = h; a->fps = fps;
    a->idx_cap = 4096;
    a->idx_offsets = (long *)calloc((size_t)a->idx_cap, sizeof(long));
    a->idx_sizes = (long *)calloc((size_t)a->idx_cap, sizeof(long));
    if (!a->idx_offsets || !a->idx_sizes) {
        fclose(a->f);
        free(a->idx_offsets);
        free(a->idx_sizes);
        free(a);
        return NULL;
    }

    wrcc(a->f, "RIFF");
    a->riff_size_pos = ftell(a->f);
    wr32(a->f, 0);
    wrcc(a->f, "AVI ");

    wrcc(a->f, "LIST");
    hdrl_size_pos = ftell(a->f);
    wr32(a->f, 0);
    wrcc(a->f, "hdrl");

    /* avih */
    wrcc(a->f, "avih");
    wr32(a->f, 56);
    wr32(a->f, (unsigned long)(1000000 / fps));   /* microseconds per frame */
    wr32(a->f, (unsigned long)w * h * 3 * fps);   /* max bytes per sec */
    wr32(a->f, 0);
    wr32(a->f, 0x10);                             /* AVIF_HASINDEX */
    wr32(a->f, 0);                                /* total frames (patched) */
    wr32(a->f, 0);
    wr32(a->f, 1);                                /* streams */
    wr32(a->f, (unsigned long)w * h * 3);         /* suggested buffer */
    wr32(a->f, (unsigned long)w);
    wr32(a->f, (unsigned long)h);
    for (i = 0; i < 4; i++)
        wr32(a->f, 0);

    /* strl */
    wrcc(a->f, "LIST");
    strl_size_pos = ftell(a->f);
    wr32(a->f, 0);
    wrcc(a->f, "strl");

    /* strh */
    wrcc(a->f, "strh");
    wr32(a->f, 56);
    wrcc(a->f, "vids");
    wrcc(a->f, "DIB ");
    wr32(a->f, 0);
    wr16(a->f, 0);
    wr16(a->f, 0);
    wr32(a->f, 0);
    wr32(a->f, 1);                                /* scale */
    wr32(a->f, (unsigned long)fps);               /* rate */
    wr32(a->f, 0);                                /* start */
    wr32(a->f, 0);                                /* length (patched) */
    wr32(a->f, (unsigned long)w * h * 3);
    wr32(a->f, 0xffffffff);
    wr32(a->f, 0);
    wr16(a->f, 0); wr16(a->f, 0);
    wr16(a->f, (unsigned)w); wr16(a->f, (unsigned)h);

    /* strf: BITMAPINFOHEADER */
    wrcc(a->f, "strf");
    wr32(a->f, 40);
    wr32(a->f, 40);
    wr32(a->f, (unsigned long)w);
    wr32(a->f, (unsigned long)h);
    wr16(a->f, 1);
    wr16(a->f, 24);
    wr32(a->f, 0);                                /* BI_RGB */
    wr32(a->f, (unsigned long)w * h * 3);
    wr32(a->f, 0); wr32(a->f, 0);
    wr32(a->f, 0); wr32(a->f, 0);

    patch32(a->f, strl_size_pos, (unsigned long)(ftell(a->f) - strl_size_pos - 4));
    patch32(a->f, hdrl_size_pos, (unsigned long)(ftell(a->f) - hdrl_size_pos - 4));

    wrcc(a->f, "LIST");
    a->movi_size_pos = ftell(a->f);
    wr32(a->f, 0);
    wrcc(a->f, "movi");
    a->movi_start = ftell(a->f);
    return a;
}

int ovv3_avi_write(ovv3_avi *a, const ovv3_image *img)
{
    int y;
    long frame_off, frame_start;
    int row_bytes = a->w * 3;
    int pad = (4 - (row_bytes % 4)) % 4;

    if (!a || !img || img->w != a->w || img->h != a->h)
        return -1;
    if (a->idx_count >= a->idx_cap) {
        long newcap = a->idx_cap * 2;
        long *no = (long *)realloc(a->idx_offsets, (size_t)newcap * sizeof(long));
        long *ns = (long *)realloc(a->idx_sizes, (size_t)newcap * sizeof(long));
        if (!no || !ns)
            return -1;
        a->idx_offsets = no;
        a->idx_sizes = ns;
        a->idx_cap = newcap;
    }

    frame_start = ftell(a->f);
    wrcc(a->f, "00db");
    wr32(a->f, (unsigned long)((row_bytes + pad) * a->h));
    frame_off = ftell(a->f);

    for (y = a->h - 1; y >= 0; y--) {          /* bottom-up */
        const unsigned char *row = img->data + (size_t)y * a->w * 3;
        int x;
        for (x = 0; x < a->w; x++) {
            fputc(row[x * 3 + 2], a->f);       /* B */
            fputc(row[x * 3 + 1], a->f);       /* G */
            fputc(row[x * 3 + 0], a->f);       /* R */
        }
        while (pad--)
            fputc(0, a->f);
        pad = (4 - (row_bytes % 4)) % 4;
    }

    a->idx_offsets[a->idx_count] = frame_start - a->movi_start + 4; /* points at data, per AVI */
    a->idx_sizes[a->idx_count] = (long)((row_bytes + ((4 - (row_bytes % 4)) % 4)) * a->h);
    a->idx_count++;
    (void)frame_off;
    return 0;
}

int ovv3_avi_close(ovv3_avi *a)
{
    long movi_end;
    long i;

    if (!a)
        return -1;
    movi_end = ftell(a->f);
    patch32(a->f, a->movi_size_pos, (unsigned long)(movi_end - a->movi_size_pos - 4));

    wrcc(a->f, "idx1");
    wr32(a->f, (unsigned long)(a->idx_count * 16));
    for (i = 0; i < a->idx_count; i++) {
        wrcc(a->f, "00db");
        wr32(a->f, 0x10);                          /* AVIIF_KEYFRAME */
        wr32(a->f, (unsigned long)a->idx_offsets[i]);
        wr32(a->f, (unsigned long)a->idx_sizes[i]);
    }
    patch32(a->f, a->riff_size_pos, (unsigned long)(ftell(a->f) - a->riff_size_pos - 4));
    /* patch total frames in avih: located at fixed offset 0x30 from file start */
    {
        long cur = ftell(a->f);
        fseek(a->f, 0x30, SEEK_SET);
        wr32(a->f, (unsigned long)a->idx_count);
        fseek(a->f, cur, SEEK_SET);
    }
    fclose(a->f);
    free(a->idx_offsets);
    free(a->idx_sizes);
    free(a);
    return 0;
}

/* ================================================================== */
/* rendering                                                          */
/* ================================================================== */

static int render_frame(const ovv3_project *pr, double t, ovv3_image *out)
{
    int li;
    ovv3_image layer;

    ovv3_image_fill(out, 0, 0, 0);

    for (li = 0; li < pr->nlayers; li++) {
        const ovv3_layer *L = &pr->layers[li];
        int ei;

        if (t < L->start || t >= L->end)
            continue;
        if (ovv3_image_alloc(&layer, pr->width, pr->height) != 0)
            return -1;

        if (L->is_color) {
            ovv3_image_fill(&layer, L->r, L->g, L->b);
        } else {
            ovv3_image_blit_scaled(&layer, &L->img);
        }

        for (ei = 0; ei < L->neffects; ei++) {
            L->effects[ei]->apply(&layer, L->params[ei], L->nparams[ei], t);
        }

        ovv3_image_blit(out, &layer, 0, 0);
        ovv3_image_free(&layer);
    }
    return 0;
}

int ovv3_render(const ovv3_project *pr, const char *out_dir, const char *out_avi)
{
    int total = (int)(pr->duration * pr->fps + 0.5);
    int i;
    ovv3_image frame;
    ovv3_avi *avi = NULL;

    if (total <= 0)
        total = 1;
    if (ovv3_image_alloc(&frame, pr->width, pr->height) != 0)
        return -1;

    if (out_avi) {
        avi = ovv3_avi_open(out_avi, pr->width, pr->height, pr->fps);
        if (!avi) {
            fprintf(stderr, "ovv3: cannot create '%s'\n", out_avi);
            ovv3_image_free(&frame);
            return -1;
        }
    }

    for (i = 0; i < total; i++) {
        double t = (double)i / pr->fps;
        if (render_frame(pr, t, &frame) != 0) {
            ovv3_image_free(&frame);
            if (avi) ovv3_avi_close(avi);
            return -1;
        }
        if (avi) {
            if (ovv3_avi_write(avi, &frame) != 0) {
                fprintf(stderr, "ovv3: AVI write failed\n");
                ovv3_image_free(&frame);
                ovv3_avi_close(avi);
                return -1;
            }
        } else if (out_dir) {
            char path[1024];
            snprintf(path, sizeof(path), "%s/frame_%04d.ppm", out_dir, i);
            if (ovv3_image_save_ppm(&frame, path) != 0) {
                ovv3_image_free(&frame);
                return -1;
            }
        }
        if ((i % 25) == 0)
            printf("render: frame %d/%d (t=%.3f)\n", i, total, t);
    }

    ovv3_image_free(&frame);
    if (avi)
        ovv3_avi_close(avi);
    return 0;
}
