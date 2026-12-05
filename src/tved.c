/* tved - the OVV3 engine: a tiny text-driven video editor that renders with ffmpeg.
 *
 * A project is a plain text file: one setting or one clip per line, so every
 * value is visible and a bug is one line to find. See `tved help` for the format.
 *
 *   tved new      project.tved                 write a commented example project
 *   tved check    project.tved                 validate; list every clip with its numbers
 *   tved timeline project.tved [WIDTH]         draw the tracks as text
 *   tved frame    project.tved TIME out.png    render one frame (fast preview)
 *   tved render   project.tved -o out.mp4 [options]
 *   tved import   project.veg [-o out.tved]    import a VEGAS 3.0 project
 *   tved veginfo  project.veg                  inspect a VEGAS 3.0 project
 *
 * This build targets Sonic Foundry VEGAS Video 3.0 only. VEGAS 4.0+ features
 * (take pitch shift, track motion) are deliberately not supported.
 *
 * Build:  cc -O2 -o tved tved.c -lm        (Termux: pkg install clang ffmpeg)
 */
#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <signal.h>
#include <time.h>

#ifdef _WIN32
#include <io.h>
#include <direct.h>
#include <process.h>
#include <windows.h>
#define popen  _popen
#define pclose _pclose
#define access _access
#define unlink _unlink
#ifndef R_OK
#define R_OK 4
#endif
#ifndef W_OK
#define W_OK 2
#endif
#ifndef F_OK
#define F_OK 0
#endif
#define mkdir(path, mode) _mkdir(path)
#define WIFEXITED(x) 1
#define WEXITSTATUS(x) (x)
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ utils */

typedef struct { char *s; size_t n, cap; } Str;

static void sa(Str *b, const char *fmt, ...)
{
    for (;;) {
        size_t room = b->cap - b->n;
        va_list ap;
        va_start(ap, fmt);
        int k = vsnprintf(b->s ? b->s + b->n : NULL, b->s ? room : 0, fmt, ap);
        va_end(ap);
        if (k < 0) { fprintf(stderr, "tved: formatting error\n"); exit(2); }
        if (b->s && (size_t)k < room) { b->n += (size_t)k; return; }
        size_t nc = b->cap ? b->cap * 2 : 1024;
        while (nc < b->n + (size_t)k + 1) nc *= 2;
        b->s = realloc(b->s, nc);
        if (!b->s) { fprintf(stderr, "tved: out of memory\n"); exit(2); }
        if (b->cap == 0) b->s[0] = 0;
        b->cap = nc;
    }
}

static void sfree(Str *b) { free(b->s); b->s = NULL; b->n = b->cap = 0; }

static void *xrealloc(void *p, size_t n)
{
    p = realloc(p, n);
    if (!p) { fprintf(stderr, "tved: out of memory\n"); exit(2); }
    return p;
}

/* Quote for /bin/sh: 'it'\''s' */
static void shq(Str *b, const char *s)
{
    sa(b, "'");
    for (; *s; s++) {
        if (*s == '\'') sa(b, "'\\''");
        else sa(b, "%c", *s);
    }
    sa(b, "'");
}

/* Escape a value for use as a filter option inside a filtergraph (two levels). */
static void fesc(Str *b, const char *s)
{
    Str one = {0};
    for (const char *p = s; *p; p++) {
        if (*p == '\\' || *p == '\'' || *p == ':') sa(&one, "\\");
        sa(&one, "%c", *p);
    }
    for (const char *p = one.s ? one.s : ""; *p; p++) {
        if (strchr("\\'[],;", *p)) sa(b, "\\");
        sa(b, "%c", *p);
    }
    sfree(&one);
}

#ifdef _WIN32
static double now_s(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
#else
static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
#endif

static int ends_with_ci(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    if (b > a) return 0;
    for (size_t i = 0; i < b; i++)
        if (tolower((unsigned char)s[a - b + i]) != tolower((unsigned char)suf[i])) return 0;
    return 1;
}

static int is_image(const char *p)
{
    return ends_with_ci(p, ".png") || ends_with_ci(p, ".jpg") || ends_with_ci(p, ".jpeg") ||
           ends_with_ci(p, ".bmp") || ends_with_ci(p, ".webp");
}

/* "12.5", "12.5s", "1:02.5", "1:00:02" -> seconds */
static int parse_time(const char *s, double *out)
{
    double parts[3];
    int n = 0;
    const char *p = s;
    while (*p) {
        char *end;
        errno = 0;
        double v = strtod(p, &end);
        if (end == p || errno || n >= 3) return 0;
        parts[n++] = v;
        p = end;
        if (*p == ':') { p++; continue; }
        if (*p == 's' && p[1] == 0) { p++; break; }
        if (*p) return 0;
    }
    if (n == 0) return 0;
    double t = 0;
    for (int i = 0; i < n; i++) t = t * 60 + parts[i];
    if (n > 1) for (int i = 1; i < n; i++) if (parts[i] < 0) return 0;
    *out = t;
    return 1;
}

static int parse_num(const char *s, double *out)
{
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || *end || errno || !isfinite(v)) return 0;
    *out = v;
    return 1;
}

/* ------------------------------------------------------------- the model */

enum { K_VIDEO, K_AUDIO, K_COLOR, K_NOISE, K_TEXT };
static const char *KNAME[] = { "video", "audio", "color", "noise", "text" };

typedef struct {
    char name[128], path[2048];
    int line, used;
    int probed, has_v, has_a;
    int w, h;              /* video size from ffprobe (0 unknown) */
    int loops, loop_line; double loop_max;   /* clips that run past the end (for one warning) */
    double dur;            /* seconds, <0 unknown */
} Media;

typedef struct {
    int kind, line, track;
    double start, len;
    int media;                       /* video / audio */
    double in, speed, pitch, vol;
    int has_rect; double x, y, w, h; /* placement on the canvas (project pixels) */
    double opacity; int flip; char blend[24];              /* flip: 1 horizontal, 2 vertical, 3 both */
    double hue, sat, bright, contrast; int invert, gray;  /* colour */
    double swirl, swirl_r;                                 /* degrees at the centre, radius 0..1 */
    double pinch, pinch_r;                                 /* -1..1 (negative = fisheye), radius */
    double wave_amp, wave_wl;                              /* vertical wave: amplitude, wavelength */
    double blur, sharpen; int pixelate, mirror, edges;      /* mirror: 1 left 2 right 3 top 4 bottom */
    int has_shadow; double sh_dx, sh_dy, sh_blur, sh_op;   /* drop shadow */
    int has_mixer; double cm[9];                           /* rgb color channel mixer */
    double motion_blur;                                    /* motion blur */
    /* audio effects */
    double vib_f, vib_d, trem_f, trem_d, echo_ms, echo_decay, reverb, bass, treble, lowpass, highpass,
           crush, fadein, fadeout;
    int chorus, flanger, phaser;
    int has_win, has_win2; double win[5], win2[5], wint;   /* Pan/Crop window: cx cy w h rot(deg) */
    int srcw, srch;                  /* the pixel frame win is measured in (default: the media's size) */
    char color[64];                  /* color / noise base / text color */
    char text[1024]; double size; int has_tx, has_ty; double tx, ty;
} Clip;

typedef struct {
    int W, H; double fps; int ar;
    char font[2048]; int rubberband; char bg[64]; double length;
    char dir[2048], file[2048];
    Media *m; int nm;
    Clip *c; int nc;
    int errors, warnings;
} Project;

static const char *BLENDS[] = { "normal", "addition", "subtract", "multiply", "screen", "overlay",
    "difference", "lighten", "darken", "softlight", "hardlight", "divide", "dodge", "burn",
    "exclusion", NULL };

static void perr(Project *P, int line, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (line) fprintf(stderr, "%s:%d: error: ", P->file, line);
    else fprintf(stderr, "%s: error: ", P->file);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    P->errors++;
}

static void pwarn(Project *P, int line, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (line) fprintf(stderr, "%s:%d: warning: ", P->file, line);
    else fprintf(stderr, "%s: warning: ", P->file);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    P->warnings++;
}

/* ------------------------------------------------------------- the parser */

#define MAXTOK 64

static int tokenize(char *line, char **tok, int max, int *bad)
{
    int n = 0;
    char *p = line, *w;
    *bad = 0;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (*p == '#' && (n == 0 || p[1] == 0 || isspace((unsigned char)p[1]))) break;
        if (n >= max) { *bad = 1; return n; }
        tok[n++] = w = p;
        char *out = p;
        int inq = 0;
        while (*p && (inq || !isspace((unsigned char)*p))) {
            if (*p == '"') { inq = !inq; p++; continue; }
            if (inq && *p == '\\' && p[1]) {
                p++;
                *out++ = (*p == 'n') ? '\n' : *p;
                p++;
                continue;
            }
            *out++ = *p++;
        }
        if (inq) { *bad = 2; return n; }
        if (*p) p++;
        *out = 0;
        (void)w;
    }
    return n;
}

static int find_media(Project *P, const char *name)
{
    for (int i = 0; i < P->nm; i++) if (!strcmp(P->m[i].name, name)) return i;
    return -1;
}

static void resolve_path(Project *P, const char *in, char *out, size_t outsz)
{
    int n;
    if (in[0] == '~' && getenv("HOME")) n = snprintf(out, outsz, "%s%s", getenv("HOME"), in + 1);
    else if (in[0] == '/' || !P->dir[0]) n = snprintf(out, outsz, "%s", in);
    else n = snprintf(out, outsz, "%.1000s/%.1000s", P->dir, in);
    if (n < 0 || (size_t)n >= outsz) { fprintf(stderr, "tved: path too long: %s\n", in); exit(1); }
}

static int parse_list(const char *s, double *v, int min, int max)
{
    int n = 0;
    char buf[256];
    snprintf(buf, sizeof buf, "%s", s);
    for (char *t = strtok(buf, ","); t; t = strtok(NULL, ",")) {
        if (n >= max || !parse_num(t, &v[n])) return -1;
        n++;
    }
    return n >= min ? n : -1;
}

static void add_clip(Project *P, Clip *c)
{
    P->c = xrealloc(P->c, sizeof(Clip) * (size_t)(P->nc + 1));
    P->c[P->nc++] = *c;
}

static void parse_clip(Project *P, int ln, char **t, int n)
{
    const char *kw = t[0];
    int kind, both = 0;
    if (!strcmp(kw, "video")) kind = K_VIDEO;
    else if (!strcmp(kw, "audio")) kind = K_AUDIO;
    else if (!strcmp(kw, "av")) { kind = K_VIDEO; both = 1; }
    else if (!strcmp(kw, "color")) kind = K_COLOR;
    else if (!strcmp(kw, "noise")) kind = K_NOISE;
    else if (!strcmp(kw, "text")) kind = K_TEXT;
    else { perr(P, ln, "unknown keyword '%s' (see `tved help`)", kw); return; }

    int need = (kind == K_NOISE) ? 4 : 5;
    if (n < need) {
        perr(P, ln, "%s needs: %s TRACK START LENGTH%s", kw, kw,
             kind == K_COLOR ? " COLOR" : kind == K_TEXT ? " \"TEXT\"" : kind == K_NOISE ? "" : " MEDIA");
        return;
    }
    Clip c;
    memset(&c, 0, sizeof c);
    c.kind = kind; c.line = ln; c.speed = 1; c.vol = 1; c.opacity = 1; c.size = 48; c.media = -1;
    c.sat = 1; c.contrast = 1; c.swirl_r = 1; c.pinch_r = 1; c.wave_wl = 32;
    strcpy(c.blend, "normal");
    strcpy(c.color, kind == K_TEXT ? "white" : "black");

    double tr;
    if (!parse_num(t[1], &tr) || tr != floor(tr)) { perr(P, ln, "track '%s' is not a whole number", t[1]); return; }
    c.track = (int)tr;
    if (!parse_time(t[2], &c.start)) { perr(P, ln, "start '%s' is not a time (seconds or m:ss.s)", t[2]); return; }
    if (!parse_time(t[3], &c.len)) { perr(P, ln, "length '%s' is not a time", t[3]); return; }
    if (c.start < 0) perr(P, ln, "start is negative (%g)", c.start);
    if (c.len <= 0) perr(P, ln, "length must be > 0 (got %g)", c.len);

    int first_opt = need;
    if (kind == K_VIDEO || kind == K_AUDIO) {
        c.media = find_media(P, t[4]);
        if (c.media < 0) perr(P, ln, "no media named '%s' (add a line: media %s FILE)", t[4], t[4]);
        else P->m[c.media].used = 1;
    } else if (kind == K_COLOR) {
        snprintf(c.color, sizeof c.color, "%s", t[4]);
    } else if (kind == K_TEXT) {
        snprintf(c.text, sizeof c.text, "%s", t[4]);
        if (!c.text[0]) perr(P, ln, "text is empty");
    }

    for (int i = first_opt; i < n; i++) {
        char *eq = strchr(t[i], '=');
        if (!eq) { perr(P, ln, "'%s' should be key=value", t[i]); continue; }
        *eq = 0;
        const char *k = t[i], *v = eq + 1;
        double d;
        int ok = 1, applies = 1;
        int vis = kind != K_AUDIO, isav = kind == K_VIDEO || kind == K_AUDIO;
        if (!strcmp(k, "in")) { applies = isav; ok = parse_time(v, &c.in) && c.in >= 0; }
        else if (!strcmp(k, "speed")) { applies = isav; ok = parse_num(v, &c.speed) && c.speed > 0; }
        else if (!strcmp(k, "pitch")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.pitch) && fabs(c.pitch) <= 60; }
        else if (!strcmp(k, "vol")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.vol) && c.vol >= 0; }
        else if (!strcmp(k, "x") || !strcmp(k, "y")) {
            applies = vis; ok = parse_num(v, &d);
            if (ok && kind == K_TEXT) { if (k[0] == 'x') { c.tx = d; c.has_tx = 1; } else { c.ty = d; c.has_ty = 1; } }
            else if (ok) { if (k[0] == 'x') c.x = d; else c.y = d; c.has_rect = 1; }
        }
        else if (!strcmp(k, "w") || !strcmp(k, "h")) {
            applies = vis && kind != K_TEXT; ok = parse_num(v, &d) && d >= 2;
            if (ok) { if (k[0] == 'w') c.w = d; else c.h = d; c.has_rect = 1; }
        }
        else if (!strcmp(k, "opacity")) { applies = vis; ok = parse_num(v, &c.opacity) && c.opacity >= 0 && c.opacity <= 1; }
        else if (!strcmp(k, "flip")) {
            applies = kind == K_VIDEO;
            if (!strcmp(v, "0")) c.flip = 0;
            else if (!strcmp(v, "1") || !strcmp(v, "h")) c.flip = 1;
            else if (!strcmp(v, "v")) c.flip = 2;
            else if (!strcmp(v, "hv") || !strcmp(v, "vh") || !strcmp(v, "both")) c.flip = 3;
            else ok = 0;
        }
        else if (!strcmp(k, "hue")) { applies = kind == K_VIDEO; ok = parse_num(v, &c.hue); }
        else if (!strcmp(k, "sat")) { applies = kind == K_VIDEO; ok = parse_num(v, &c.sat) && c.sat >= 0 && c.sat <= 10; }
        else if (!strcmp(k, "bright")) { applies = kind == K_VIDEO; ok = parse_num(v, &c.bright) && c.bright >= -1 && c.bright <= 1; }
        else if (!strcmp(k, "contrast")) { applies = kind == K_VIDEO; ok = parse_num(v, &c.contrast) && c.contrast >= -10 && c.contrast <= 10; }
        else if (!strcmp(k, "invert")) { applies = kind == K_VIDEO; ok = parse_num(v, &d) && (d == 0 || d == 1); c.invert = (int)d; }
        else if (!strcmp(k, "gray")) { applies = kind == K_VIDEO; ok = parse_num(v, &d) && (d == 0 || d == 1); c.gray = (int)d; }
        else if (!strcmp(k, "bulge") || !strcmp(k, "pinch") || !strcmp(k, "fisheye")) {
            applies = kind == K_VIDEO;
            double pv[2] = {0, 1};
            ok = parse_list(v, pv, 1, 2) > 0 && fabs(pv[0]) <= 1 && pv[1] > 0 && pv[1] <= 2;
            c.pinch = k[0] == 'p' ? pv[0] : -pv[0];
            c.pinch_r = pv[1];
        }
        else if (!strcmp(k, "blur")) { applies = kind == K_VIDEO; ok = parse_num(v, &c.blur) && c.blur >= 0 && c.blur <= 100; }
        else if (!strcmp(k, "sharpen")) { applies = kind == K_VIDEO; ok = parse_num(v, &c.sharpen) && c.sharpen >= 0 && c.sharpen <= 5; }
        else if (!strcmp(k, "pixelate")) { applies = kind == K_VIDEO; ok = parse_num(v, &d) && d >= 2 && d <= 200; c.pixelate = (int)d; }
        else if (!strcmp(k, "edges")) { applies = kind == K_VIDEO; ok = parse_num(v, &d) && (d == 0 || d == 1); c.edges = (int)d; }
        else if (!strcmp(k, "mirror")) {
            applies = kind == K_VIDEO;
            c.mirror = !strcmp(v, "left") ? 1 : !strcmp(v, "right") ? 2 : !strcmp(v, "top") ? 3 : !strcmp(v, "bottom") ? 4 : 0;
            ok = c.mirror != 0;
        }
        else if (!strcmp(k, "shadow")) {
            applies = kind == K_VIDEO;
            double sv[4] = {8, 8, 6, 0.6};
            int n2 = parse_list(v, sv, 1, 4);
            if (n2 == 1 && sv[0] == 1) { sv[0] = 8; }
            ok = n2 > 0 && sv[2] >= 0 && sv[3] >= 0 && sv[3] <= 1;
            c.has_shadow = ok; c.sh_dx = sv[0]; c.sh_dy = n2 >= 2 ? sv[1] : sv[0]; c.sh_blur = sv[2]; c.sh_op = sv[3];
        }
        else if (!strcmp(k, "channelmixer") || !strcmp(k, "mixer")) {
            applies = kind == K_VIDEO;
            double cv[9] = {1,0,0, 0,1,0, 0,0,1};
            int n2 = parse_list(v, cv, 1, 9);
            ok = n2 > 0;
            c.has_mixer = ok;
            for (int mi = 0; mi < 9; mi++) c.cm[mi] = cv[mi];
        }
        else if (!strcmp(k, "motionblur") || !strcmp(k, "mblur")) {
            applies = kind == K_VIDEO;
            ok = parse_num(v, &d) && d >= 0 && d <= 50;
            c.motion_blur = d;
        }
        else if (!strcmp(k, "vibrato") || !strcmp(k, "tremolo")) {
            applies = kind == K_AUDIO || both;
            double av[2] = {5, 0.5};
            ok = parse_list(v, av, 1, 2) > 0 && av[0] > 0.1 && av[0] <= 20000 && av[1] >= 0 && av[1] <= 1;
            if (k[0] == 'v') { c.vib_f = av[0]; c.vib_d = av[1]; } else { c.trem_f = av[0]; c.trem_d = av[1]; }
        }
        else if (!strcmp(k, "echo")) {
            applies = kind == K_AUDIO || both;
            double ev[2] = {250, 0.4};
            ok = parse_list(v, ev, 1, 2) > 0 && ev[0] > 0 && ev[0] <= 90000 && ev[1] > 0 && ev[1] <= 1;
            c.echo_ms = ev[0]; c.echo_decay = ev[1];
        }
        else if (!strcmp(k, "reverb")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.reverb) && c.reverb > 0 && c.reverb <= 1; }
        else if (!strcmp(k, "chorus") || !strcmp(k, "flanger") || !strcmp(k, "phaser")) {
            applies = kind == K_AUDIO || both; ok = parse_num(v, &d) && (d == 0 || d == 1);
            if (k[0] == 'c') c.chorus = (int)d; else if (k[0] == 'f') c.flanger = (int)d; else c.phaser = (int)d;
        }
        else if (!strcmp(k, "bass")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.bass) && fabs(c.bass) <= 40; }
        else if (!strcmp(k, "treble")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.treble) && fabs(c.treble) <= 40; }
        else if (!strcmp(k, "lowpass")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.lowpass) && c.lowpass >= 20; }
        else if (!strcmp(k, "highpass")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.highpass) && c.highpass >= 10; }
        else if (!strcmp(k, "crush")) { applies = kind == K_AUDIO || both; ok = parse_num(v, &c.crush) && c.crush >= 1 && c.crush <= 16; }
        else if (!strcmp(k, "fadein")) { applies = kind == K_AUDIO || both; ok = parse_time(v, &c.fadein) && c.fadein > 0; }
        else if (!strcmp(k, "fadeout")) { applies = kind == K_AUDIO || both; ok = parse_time(v, &c.fadeout) && c.fadeout > 0; }
        else if (!strcmp(k, "swirl")) {
            applies = kind == K_VIDEO;
            double sv[2] = {0, 1};
            int n2 = parse_list(v, sv, 1, 2);
            ok = n2 > 0 && fabs(sv[0]) <= 3600 && sv[1] > 0 && sv[1] <= 2;
            c.swirl = sv[0]; c.swirl_r = sv[1];
        }
        else if (!strcmp(k, "wave")) {
            applies = kind == K_VIDEO;
            ok = parse_num(v, &c.wave_amp) && fabs(c.wave_amp) <= 500;
        }
        else if (!strcmp(k, "wavelength") || !strcmp(k, "wl")) {
            applies = kind == K_VIDEO;
            ok = parse_num(v, &c.wave_wl) && c.wave_wl >= 1 && c.wave_wl <= 100000;
        }
        else if (!strcmp(k, "blend")) {
            applies = vis; ok = 0;
            for (int b = 0; BLENDS[b]; b++) if (!strcmp(v, BLENDS[b])) ok = 1;
            if (ok) snprintf(c.blend, sizeof c.blend, "%s", v);
            else { perr(P, ln, "blend '%s' is not one of: normal addition subtract multiply screen overlay difference lighten darken softlight hardlight divide dodge burn exclusion", v); continue; }
        }
        else if (!strcmp(k, "win")) { applies = kind == K_VIDEO; ok = parse_list(v, c.win, 4, 5) > 0; c.has_win = ok; }
        else if (!strcmp(k, "win2")) { applies = kind == K_VIDEO; ok = parse_list(v, c.win2, 4, 5) > 0; c.has_win2 = ok; }
        else if (!strcmp(k, "src")) {
            applies = kind == K_VIDEO; char xx;
            ok = sscanf(v, "%d%c%d", &c.srcw, &xx, &c.srch) == 3 && (xx == 'x' || xx == 'X') && c.srcw >= 2 && c.srch >= 2;
        }
        else if (!strcmp(k, "wint")) { applies = kind == K_VIDEO; ok = parse_time(v, &c.wint) && c.wint > 0; }
        else if (!strcmp(k, "size")) { applies = kind == K_TEXT; ok = parse_num(v, &c.size) && c.size >= 4; }
        else if (!strcmp(k, "color")) { applies = kind == K_TEXT || kind == K_NOISE; snprintf(c.color, sizeof c.color, "%s", v); }
        else { perr(P, ln, "unknown option '%s' for %s %s clip", k, kw[0] == 'a' ? "an" : "a", kw); continue; }
        if (!applies) { perr(P, ln, "option '%s' does not apply to %s %s clip", k, kw[0] == 'a' ? "an" : "a", kw); continue; }
        if (!ok) perr(P, ln, "bad value for %s: '%s'", k, v);
    }
    if (c.has_win) {
        if (c.win[2] < 1 || c.win[3] < 1) perr(P, ln, "win width/height must be >= 1");
        if (!c.has_win2) memcpy(c.win2, c.win, sizeof c.win);
        if (c.has_win2 && (c.win2[2] < 1 || c.win2[3] < 1)) perr(P, ln, "win2 width/height must be >= 1");
    } else if (c.has_win2) perr(P, ln, "win2 needs win (the starting window)");
    add_clip(P, &c);
    if (both) {
        Clip a = c;
        a.kind = K_AUDIO;
        add_clip(P, &a);
    }
}

static int load_project(Project *P, const char *file)
{
    memset(P, 0, sizeof *P);
    P->W = 1280; P->H = 720; P->fps = 25; P->ar = 44100; P->rubberband = 0;
    strcpy(P->bg, "black");
    snprintf(P->file, sizeof P->file, "%s", file);
    const char *sl = strrchr(file, '/');
    if (sl) snprintf(P->dir, sizeof P->dir, "%.*s", (int)(sl - file), file);
    FILE *f = fopen(file, "r");
    if (!f) { fprintf(stderr, "tved: can't open %s: %s\n", file, strerror(errno)); return 0; }
    char line[8192];
    int ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        size_t L = strlen(line);
        if (L == sizeof line - 1 && line[L - 1] != '\n') { perr(P, ln, "line too long"); break; }
        char *t[MAXTOK];
        int bad;
        int n = tokenize(line, t, MAXTOK, &bad);
        if (bad == 1) { perr(P, ln, "too many words on one line"); continue; }
        if (bad == 2) { perr(P, ln, "a \"quote\" is not closed"); continue; }
        if (n == 0) continue;
        const char *k = t[0];
        if (!strcmp(k, "size")) {
            int w, h; char x;
            if (n != 2 || sscanf(t[1], "%d%c%d", &w, &x, &h) != 3 || (x != 'x' && x != 'X') || w < 16 || h < 16)
                perr(P, ln, "size should look like 1280x720");
            else { P->W = w & ~1; P->H = h & ~1; }
        } else if (!strcmp(k, "fps")) {
            if (n != 2 || !parse_num(t[1], &P->fps) || P->fps <= 0 || P->fps > 240) perr(P, ln, "fps should be a number like 25");
        } else if (!strcmp(k, "rate")) {
            double r;
            if (n != 2 || !parse_num(t[1], &r) || r < 8000 || r > 192000) perr(P, ln, "rate should be a sample rate like 44100");
            else P->ar = (int)r;
        } else if (!strcmp(k, "font")) {
            if (n != 2) perr(P, ln, "font needs one file name");
            else resolve_path(P, t[1], P->font, sizeof P->font);
        } else if (!strcmp(k, "pitch")) {
            if (n != 2 || (strcmp(t[1], "rubberband") && strcmp(t[1], "resample")))
                perr(P, ln, "pitch should be 'rubberband' (better) or 'resample' (faster)");
            else P->rubberband = !strcmp(t[1], "rubberband");
        } else if (!strcmp(k, "background")) {
            if (n != 2) perr(P, ln, "background needs one colour");
            else snprintf(P->bg, sizeof P->bg, "%s", t[1]);
        } else if (!strcmp(k, "length")) {
            if (n != 2 || !parse_time(t[1], &P->length) || P->length <= 0) perr(P, ln, "length should be a time");
        } else if (!strcmp(k, "media")) {
            if (n != 3) { perr(P, ln, "media needs: media NAME FILE"); continue; }
            if (find_media(P, t[1]) >= 0) { perr(P, ln, "media '%s' is defined twice", t[1]); continue; }
            P->m = xrealloc(P->m, sizeof(Media) * (size_t)(P->nm + 1));
            Media *m = &P->m[P->nm++];
            memset(m, 0, sizeof *m);
            snprintf(m->name, sizeof m->name, "%s", t[1]);
            resolve_path(P, t[2], m->path, sizeof m->path);
            m->line = ln; m->dur = -1;
        } else {
            parse_clip(P, ln, t, n);
        }
    }
    fclose(f);
    if (P->font[0] && access(P->font, R_OK) != 0) perr(P, 0, "font file not found: %s", P->font);
    for (int i = 0; i < P->nm; i++) {
        if (access(P->m[i].path, R_OK) != 0) perr(P, P->m[i].line, "media file not found: %s", P->m[i].path);
        else if (!P->m[i].used) pwarn(P, P->m[i].line, "media '%s' is never used", P->m[i].name);
    }
    if (P->nc == 0 && !P->errors) perr(P, 0, "the project has no clips");
    return P->errors == 0;
}

/* --------------------------------------------------- probing and checking */

static void probe(Project *P, Media *m)
{
    if (m->probed) return;
    m->probed = 1;
    Str cmd = {0};
    sa(&cmd, "ffprobe -v error -show_entries format=duration:stream=codec_type,width,height -of default=nw=1 ");
    shq(&cmd, m->path);
    sa(&cmd, " 2>/dev/null");
    FILE *f = popen(cmd.s, "r");
    sfree(&cmd);
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "codec_type=video", 16)) m->has_v = 1;
        else if (!strncmp(line, "codec_type=audio", 16)) m->has_a = 1;
        else if (!strncmp(line, "width=", 6) && !m->w) m->w = atoi(line + 6);
        else if (!strncmp(line, "height=", 7) && !m->h) m->h = atoi(line + 7);
        else if (!strncmp(line, "duration=", 9)) {
            double d;
            line[strcspn(line, "\r\n")] = 0;
            if (parse_num(line + 9, &d)) m->dur = d;
        }
    }
    if (pclose(f) != 0 && !m->has_v && !m->has_a) {
        m->probed = 2;
        m->has_v = m->has_a = 1;
    }
    if (is_image(m->path)) { m->has_v = 1; m->dur = -1; }
    (void)P;
}

static double project_end(Project *P)
{
    double e = 0;
    for (int i = 0; i < P->nc; i++) if (P->c[i].start + P->c[i].len > e) e = P->c[i].start + P->c[i].len;
    if (P->length > 0) e = P->length;
    return ceil(e * P->fps - 1e-3) / P->fps;
}

static void loop_summary(Project *P);

static void deep_check(Project *P, int verbose_overlap)
{
    for (int i = 0; i < P->nm; i++)
        if (P->m[i].used && access(P->m[i].path, R_OK) == 0) probe(P, &P->m[i]);
    for (int i = 0; i < P->nc; i++) {
        Clip *c = &P->c[i];
        if ((c->kind == K_VIDEO || c->kind == K_AUDIO) && c->media >= 0 && P->m[c->media].probed) {
            Media *m = &P->m[c->media];
            if (c->kind == K_VIDEO && !m->has_v) perr(P, c->line, "'%s' has no video stream", m->name);
            if (c->kind == K_VIDEO && c->has_win && !c->srcw) {
                if (m->w > 0 && m->h > 0) { c->srcw = m->w; c->srch = m->h; }
                else perr(P, c->line, "win needs the source size: add src=WIDTHxHEIGHT");
            }
            if (c->kind == K_AUDIO && !m->has_a) perr(P, c->line, "'%s' has no audio stream (use 'video' instead of 'av')", m->name);
            double need = c->in + c->len * c->speed;
            if (m->dur > 0 && need > m->dur + 0.02) {
                if (!m->loops++) m->loop_line = c->line;
                if (need > m->loop_max) m->loop_max = need;
            }
        }
        if (c->kind != K_AUDIO && c->kind != K_TEXT) {
            double w = c->w ? c->w : P->W, h = c->h ? c->h : P->H;
            if (c->x >= P->W || c->y >= P->H || c->x + w <= 0 || c->y + h <= 0)
                pwarn(P, c->line, "the clip is completely outside the %dx%d frame", P->W, P->H);
            if (strcmp(c->blend, "normal") && c->kind == K_VIDEO)
                perr(P, c->line, "blend=%s only works on color/noise clips", c->blend);
        }
        if (P->length > 0 && c->start >= P->length)
            pwarn(P, c->line, "starts at %.3f s, after the project length %.3f s (never shown)", c->start, P->length);
        for (int j = 0; j < i && verbose_overlap; j++) {
            Clip *o = &P->c[j];
            if (o->track != c->track || (o->kind == K_AUDIO) != (c->kind == K_AUDIO)) continue;
            if (o->line == c->line) continue;
            double a = fmax(o->start, c->start), b = fmin(o->start + o->len, c->start + c->len);
            if (b - a > 0.0005)
                pwarn(P, c->line, "overlaps line %d on %s track %d for %.3f s", o->line,
                      c->kind == K_AUDIO ? "audio" : "video", c->track, b - a);
        }
    }
    loop_summary(P);
}

static void loop_summary(Project *P)
{
    for (int i = 0; i < P->nm; i++) {
        Media *m = &P->m[i];
        if (m->loops)
            pwarn(P, m->loop_line, "%d clip(s) use %s past its end (up to %.2f s; it is %.2f s long): they loop it",
                  m->loops, m->name, m->loop_max, m->dur);
        m->loops = 0; m->loop_max = 0;
    }
}

static int cmp_vis(const void *a, const void *b)
{
    const Clip *x = *(Clip *const *)a, *y = *(Clip *const *)b;
    if (x->track != y->track) return x->track - y->track;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    return x->line - y->line;
}

static void print_table(Project *P)
{
    printf("%dx%d  %g fps  %d Hz  length %.3f s  pitch=%s\n", P->W, P->H, P->fps, P->ar,
           project_end(P), P->rubberband ? "rubberband" : "resample");
    for (int i = 0; i < P->nm; i++) {
        Media *m = &P->m[i];
        printf("media %-14s %s", m->name, m->path);
        if (m->probed == 1) printf("  [%s%s%s, %.3f s]", m->has_v ? "video" : "", m->has_v && m->has_a ? "+" : "",
                                   m->has_a ? "audio" : "", m->dur);
        printf("\n");
    }
    printf("\n%-5s %-5s %3s %9s %9s  %-14s %s\n", "line", "kind", "trk", "start", "end", "source", "details");
    Clip **v = malloc(sizeof(Clip *) * (size_t)P->nc);
    for (int i = 0; i < P->nc; i++) v[i] = &P->c[i];
    qsort(v, (size_t)P->nc, sizeof *v, cmp_vis);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < P->nc; i++) {
            Clip *c = v[i];
            if ((c->kind == K_AUDIO) != pass) continue;
            char src[64];
            if (c->kind == K_VIDEO || c->kind == K_AUDIO) snprintf(src, sizeof src, "%.63s", c->media >= 0 ? P->m[c->media].name : "?");
            else if (c->kind == K_TEXT) snprintf(src, sizeof src, "\"%.11s\"", c->text);
            else snprintf(src, sizeof src, "%.63s", c->kind == K_COLOR ? c->color : "noise");
            printf("%-5d %-5s %3d %9.3f %9.3f  %-14s", c->line, KNAME[c->kind], c->track, c->start, c->start + c->len, src);
            if (c->kind == K_VIDEO || c->kind == K_AUDIO)
                printf(" src %.3f-%.3f", c->in, c->in + c->len * c->speed);
            if (c->speed != 1) printf(" speed %g", c->speed);
            if (c->pitch) printf(" pitch %+g", c->pitch);
            if (c->vol != 1) printf(" vol %g", c->vol);
            if (c->has_rect) printf(" at %g,%g %gx%g", c->x, c->y, c->w ? c->w : P->W, c->h ? c->h : P->H);
            if (c->has_win) {
                if (c->srcw) printf(" src %dx%d", c->srcw, c->srch);
                printf(" win %g,%g %gx%g", c->win[0], c->win[1], c->win[2], c->win[3]);
                if (c->has_win2) printf("->%g,%g %gx%g", c->win2[0], c->win2[1], c->win2[2], c->win2[3]);
            }
            if (c->flip) printf(" flip=%s", c->flip == 1 ? "h" : c->flip == 2 ? "v" : "hv");
            if (c->hue) printf(" hue %g", c->hue);
            if (c->sat != 1) printf(" sat %g", c->sat);
            if (c->bright) printf(" bright %g", c->bright);
            if (c->contrast != 1) printf(" contrast %g", c->contrast);
            if (c->gray) printf(" gray");
            if (c->invert) printf(" invert");
            if (c->has_mixer) printf(" channelmixer=%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f",
                c->cm[0], c->cm[1], c->cm[2], c->cm[3], c->cm[4], c->cm[5], c->cm[6], c->cm[7], c->cm[8]);
            if (c->swirl) printf(" swirl %g,%g", c->swirl, c->swirl_r);
            if (c->pinch) printf(" bulge %g,%g", -c->pinch, c->pinch_r);
            if (c->wave_amp) printf(" wave %g wavelength %g", c->wave_amp, c->wave_wl);
            if (c->blur) printf(" blur %g", c->blur);
            if (c->sharpen) printf(" sharpen %g", c->sharpen);
            if (c->motion_blur) printf(" motionblur=%g", c->motion_blur);
            if (c->pixelate) printf(" pixelate %d", c->pixelate);
            if (c->mirror) printf(" mirror=%s", c->mirror == 1 ? "left" : c->mirror == 2 ? "right" : c->mirror == 3 ? "top" : "bottom");
            if (c->edges) printf(" edges");
            if (c->has_shadow) printf(" shadow %g,%g,%g,%g", c->sh_dx, c->sh_dy, c->sh_blur, c->sh_op);
            if (c->kind == K_AUDIO) {
                if (c->vib_f) printf(" vibrato %g,%g", c->vib_f, c->vib_d);
                if (c->trem_f) printf(" tremolo %g,%g", c->trem_f, c->trem_d);
                if (c->echo_ms) printf(" echo %g,%g", c->echo_ms, c->echo_decay);
                if (c->reverb) printf(" reverb %g", c->reverb);
                if (c->chorus) printf(" chorus");
                if (c->flanger) printf(" flanger");
                if (c->phaser) printf(" phaser");
                if (c->bass) printf(" bass %+g", c->bass);
                if (c->treble) printf(" treble %+g", c->treble);
                if (c->lowpass) printf(" lowpass %g", c->lowpass);
                if (c->highpass) printf(" highpass %g", c->highpass);
                if (c->crush) printf(" crush %g", c->crush);
                if (c->fadein) printf(" fadein %g", c->fadein);
                if (c->fadeout) printf(" fadeout %g", c->fadeout);
            }
            if (c->opacity != 1) printf(" opacity %g", c->opacity);
            if (strcmp(c->blend, "normal")) printf(" blend %s", c->blend);
            printf("\n");
        }
    free(v);
}

/* --------------------------------------------------------------- timeline */

static void draw_timeline(Project *P, int width)
{
    double T = project_end(P);
    if (T <= 0) T = 1;
    int cols = width - 12;
    if (cols < 10) cols = 10;
    int tmin = 1 << 30, tmax = -(1 << 30);
    for (int i = 0; i < P->nc; i++) {
        if (P->c[i].track < tmin) tmin = P->c[i].track;
        if (P->c[i].track > tmax) tmax = P->c[i].track;
    }
    char *row = malloc((size_t)cols + 1);
    printf("%11s", "");
    for (int x = 0; x < cols; x++) {
        double t = T * x / cols, t2 = T * (x + 1) / cols;
        double step = T > 120 ? 30 : T > 30 ? 10 : T > 8 ? 2 : 1;
        putchar(floor(t2 / step) > floor(t / step) || x == 0 ? '|' : ' ');
    }
    printf("  0..%.2fs\n", T);
    for (int pass = 0; pass < 2; pass++)
        for (int tr = tmax; tr >= tmin; tr--) {
            int any = 0;
            memset(row, '.', (size_t)cols);
            row[cols] = 0;
            for (int i = 0; i < P->nc; i++) {
                Clip *c = &P->c[i];
                if (c->track != tr || (c->kind == K_AUDIO) != pass) continue;
                any = 1;
                int a = (int)floor(c->start / T * cols), b = (int)ceil((c->start + c->len) / T * cols);
                if (b <= a) b = a + 1;
                char ch = c->kind == K_VIDEO ? 'V' : c->kind == K_AUDIO ? 'a' : c->kind == K_COLOR ? 'C' :
                          c->kind == K_NOISE ? 'N' : 'T';
                for (int x = a; x < b && x < cols; x++) if (x >= 0) row[x] = ch;
                if (b - a >= 3 && a >= 0 && a < cols) row[a] = '|';
            }
            for (int i = 0; i < P->nc; i++)
                for (int j = i + 1; j < P->nc; j++) {
                    Clip *c = &P->c[i], *d = &P->c[j];
                    if (c->track != tr || d->track != tr || (c->kind == K_AUDIO) != pass ||
                        (d->kind == K_AUDIO) != pass || c->line == d->line) continue;
                    double lo = fmax(c->start, d->start), hi = fmin(c->start + c->len, d->start + d->len);
                    if (hi - lo <= 0.0005) continue;
                    int a = (int)floor(lo / T * cols), b = (int)ceil(hi / T * cols);
                    for (int x = a; x < b && x < cols; x++) if (x >= 0) row[x] = '!';
                }
            if (any) printf("%-5s %4d  %s\n", pass ? "audio" : "video", tr, row);
        }
    printf("\nV video  a audio  C color  N noise  T text  | clip start  ! overlap on one track"
           "\nhigher video tracks are drawn on top\n");
    free(row);
}

/* -------------------------------------------------------------- rendering */

typedef struct {
    const char *out, *vcodec, *preset, *vb, *ab;
    int crf, W, H, jobs, keep, print_only, no_audio, scale_given, shared;
    double from, to, chunk;
} Opt;

static int g_newfc = -1;

static void detect_ffmpeg(void)
{
    if (g_newfc >= 0) return;
    g_newfc = 0;
    FILE *f = popen("ffmpeg -hide_banner -version 2>/dev/null", "r");
    if (!f) return;
    char line[256];
    if (fgets(line, sizeof line, f)) {
        const char *p = strstr(line, "version ");
        if (p) {
            p += 8;
            if (*p == 'n') p++;
            if (isdigit((unsigned char)*p) && atoi(p) >= 7) g_newfc = 1;
        }
    }
    while (fgets(line, sizeof line, f)) {}
    pclose(f);
}

static void atempo(Str *f, double r)
{
    while (r > 2.0) { sa(f, ",atempo=2.0"); r /= 2.0; }
    while (r < 0.5) { sa(f, ",atempo=0.5"); r /= 0.5; }
    if (fabs(r - 1) > 1e-6) sa(f, ",atempo=%.6f", r);
}

static int cut(const Clip *c, double t0, double t1, double *rel, double *in, double *ln, double *skip)
{
    double s = c->start, e = c->start + c->len, lo = fmax(s, t0), hi = fmin(e, t1);
    if (hi - lo < 0.0005) return 0;
    *rel = lo - t0; *ln = hi - lo; *skip = lo - s; *in = c->in + (lo - s) * c->speed;
    return 1;
}

static int frames(const Clip *c, double t0, double t1, double fps, double *in, double *skip, long *R, long *N)
{
    long T0 = lround(t0 * fps), T1 = lround(t1 * fps);
    long S = lround(c->start * fps), E = lround((c->start + c->len) * fps);
    long a = S > T0 ? S : T0, b = E < T1 ? E : T1;
    if (b <= a) return 0;
    *R = a - T0; *N = b - a;
    *skip = (double)(a - S) / fps;
    *in = c->in + *skip * c->speed;
    return 1;
}

static int even(double v) { int i = (int)lround(v / 2) * 2; return i < 2 ? 2 : i; }

static void lerp(Str *b, double p, double q, double skip, double T)
{
    sa(b, "(%.5f+(%.5f)*min(1,(t+%.6f)/%.6f))", p, q - p, skip, T);
}

static int swirl_maps(const char *dir, int w, int h, double deg, double rad, double pinch, double prad,
                      double wamp, double wl, char *xp, char *yp, size_t n)
{
    snprintf(xp, n, "%s/warp_%dx%d_%g_%g_%g_%g_%g_%g_x.pgm", dir, w, h, deg, rad, pinch, prad, wamp, wl);
    snprintf(yp, n, "%s/warp_%dx%d_%g_%g_%g_%g_%g_%g_y.pgm", dir, w, h, deg, rad, pinch, prad, wamp, wl);
    if (access(xp, R_OK) == 0 && access(yp, R_OK) == 0) return 1;
    FILE *fx = fopen(xp, "wb"), *fy = fopen(yp, "wb");
    if (!fx || !fy) {
        fprintf(stderr, "tved: can't write swirl maps in %s\n", dir);
        if (fx) fclose(fx);
        if (fy) fclose(fy);
        return 0;
    }
    fprintf(fx, "P5\n%d %d\n65535\n", w, h);
    fprintf(fy, "P5\n%d %d\n65535\n", w, h);
    double cx = (w - 1) / 2.0, cy = (h - 1) / 2.0, R = rad * (w < h ? w : h) / 2.0, a = deg * M_PI / 180;
    double RP = prad * (w < h ? w : h) / 2.0, pw = pow(2, -1.3 * pinch);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double dx = x - cx, dy = y - cy, r = sqrt(dx * dx + dy * dy), sx, sy;
            if (r < R && deg != 0) {
                double t = a * (1 - r / R) * (1 - r / R), ux = dx * cos(t) - dy * sin(t), uy = dx * sin(t) + dy * cos(t);
                dx = ux; dy = uy;
            }
            r = sqrt(dx * dx + dy * dy);
            if (r < RP && r > 0 && pinch != 0) {
                double k = RP * pow(r / RP, pw) / r;
                dx *= k; dy *= k;
            }
            sx = cx + dx; sy = cy + dy;
            if (wamp != 0 && wl > 0) sy += wamp * sin(2 * M_PI * sx / wl);
            long ix = lround(sx), iy = lround(sy);
            if (ix < 0) ix = 0;
            if (ix > w - 1) ix = w - 1;
            if (iy < 0) iy = 0;
            if (iy > h - 1) iy = h - 1;
            fputc((int)(ix >> 8), fx); fputc((int)(ix & 255), fx);
            fputc((int)(iy >> 8), fy); fputc((int)(iy & 255), fy);
        }
    fclose(fx);
    fclose(fy);
    return 1;
}

static void effects(Str *f, Project *P, Clip *c, int w, int h, const char *workdir, int lbl)
{
    if (c->bright != 0 || c->contrast != 1 || c->hue != 0 || c->sat != 1 || c->gray || c->has_mixer)
        sa(f, ",format=yuva420p");
    if (c->bright != 0 || c->contrast != 1)
        sa(f, ",eq=brightness=%.4f:contrast=%.4f", c->bright, c->contrast);
    if (c->hue != 0 || c->sat != 1 || c->gray)
        sa(f, ",hue=h=%.4f:s=%.4f", c->hue, c->gray ? 0.0 : c->sat);
    if (c->has_mixer)
        sa(f, ",colorchannelmixer=rr=%.4f:rg=%.4f:rb=%.4f:gr=%.4f:gg=%.4f:gb=%.4f:br=%.4f:bg=%.4f:bb=%.4f",
           c->cm[0], c->cm[1], c->cm[2], c->cm[3], c->cm[4], c->cm[5], c->cm[6], c->cm[7], c->cm[8]);
    if (c->invert) sa(f, ",negate");
    if (c->blur > 0) sa(f, ",gblur=sigma=%.3f", c->blur * h / P->H > 0.3 ? c->blur * h / P->H : 0.3);
    if (c->sharpen > 0) sa(f, ",unsharp=5:5:%.3f:5:5:0", c->sharpen);
    if (c->motion_blur > 0) sa(f, ",motionblur=frames=%.0f", c->motion_blur);
    if (c->edges) sa(f, ",edgedetect=low=0.08:high=0.25");
    if (c->pixelate) {
        int pw = w / c->pixelate, ph = h / c->pixelate;
        sa(f, ",scale=%d:%d:flags=area,scale=%d:%d:flags=neighbor", pw < 2 ? 2 : pw, ph < 2 ? 2 : ph, w, h);
    }
    if (c->mirror) {
        int horiz = c->mirror <= 2, first = c->mirror == 1 || c->mirror == 3;
        if (horiz) sa(f, ",crop=%d:%d:%d:0", w / 2, h, c->mirror == 1 ? 0 : w - w / 2);
        else sa(f, ",crop=%d:%d:0:%d", w, h / 2, c->mirror == 3 ? 0 : h - h / 2);
        sa(f, ",split[ma%d][mb%d];[mb%d]%s[mc%d];", lbl, lbl, lbl, horiz ? "hflip" : "vflip", lbl);
        if (first) sa(f, "[ma%d][mc%d]", lbl, lbl); else sa(f, "[mc%d][ma%d]", lbl, lbl);
        sa(f, "%s", horiz ? "hstack" : "vstack");
    }
    if (c->swirl != 0 || c->pinch != 0 || c->wave_amp != 0) {
        char xp[2400], yp[2400];
        if (swirl_maps(workdir, w, h, c->swirl, c->swirl_r, c->pinch, c->pinch_r,
                       c->wave_amp, c->wave_wl, xp, yp, sizeof xp)) {
            sa(f, "[sw%d];movie=", lbl); fesc(f, xp);
            sa(f, ",loop=loop=-1:size=1,setpts=N/%g/TB[sx%d];movie=", P->fps, lbl); fesc(f, yp);
            sa(f, ",loop=loop=-1:size=1,setpts=N/%g/TB[sy%d];[sw%d][sx%d][sy%d]remap=fill=black:format=color",
               P->fps, lbl, lbl, lbl, lbl);
        }
    }
}

static void shadow(Str *f, Project *P, Clip *c, int *w, int *h, int *ox, int *oy, double rx, double ry, int lbl)
{
    if (!c->has_shadow) return;
    int dx = (int)lround(c->sh_dx * rx), dy = (int)lround(c->sh_dy * ry), b = (int)lround(c->sh_blur * ry);
    int m = 2 * b + 2, L = (dx < 0 ? -dx : 0) + m, T = (dy < 0 ? -dy : 0) + m;
    int CW = even(*w + abs(dx) + 2 * m), CH = even(*h + abs(dy) + 2 * m);
    sa(f, ",format=yuva420p,split[shp%d][shs%d];[shs%d]format=rgba,"
          "colorchannelmixer=rr=0:rg=0:rb=0:gr=0:gg=0:gb=0:br=0:bg=0:bb=0:aa=%.4f,"
          "pad=%d:%d:%d:%d:color=black@0,format=yuva420p", lbl, lbl, lbl, c->sh_op, CW, CH, L + dx, T + dy);
    if (b > 0) sa(f, ",gblur=sigma=%d", b);
    sa(f, "[shb%d];[shb%d][shp%d]overlay=x=%d:y=%d:format=auto", lbl, lbl, lbl, L, T);
    *ox -= L; *oy -= T; *w = CW; *h = CH;
    (void)P;
}

static void video_chain(Str *f, Project *P, const Opt *o, Clip *c, double in, double ln, long R, long N,
                        double skip, int *outw, int *outh, int *ox, int *oy, int lbl, const char *workdir)
{
    double rx = (double)o->W / P->W, ry = (double)o->H / P->H, fps = P->fps;
    int RW = even((c->w ? c->w : P->W) * rx), RH = even((c->h ? c->h : P->H) * ry);
    int Sw, Sh;
    sa(f, "trim=start=%.6f:duration=%.6f,setpts=(PTS-%.6f/TB)/%.6f,fps=%g:start_time=0,trim=end_frame=%ld",
       in, (ln + 2.0 / fps) * c->speed, in, c->speed, fps, N);
    if (c->has_win) {
        int SW = c->srcw, SH = c->srch, fh = c->flip & 1, fv = c->flip & 2;
        double *k0 = c->win, *k1 = c->win2;
        double T = c->wint > 0 ? c->wint : (c->has_win2 ? c->len : 1.0);
        double cx0 = fh ? SW - k0[0] : k0[0], cx1 = fh ? SW - k1[0] : k1[0];
        double cy0 = fv ? SH - k0[1] : k0[1], cy1 = fv ? SH - k1[1] : k1[1];
        Media *m = &P->m[c->media];
        int FW = SW, FH = SH;
        double fcx0 = cx0, fcx1 = cx1, fcy0 = cy0, fcy1 = cy1;
        int same_size = m->w == SW && m->h == SH;
        int fixed_zoom = fabs(k0[2] - k1[2]) < 1e-6 && fabs(k0[3] - k1[3]) < 1e-6;
        int turned = fabs(k0[4]) > 1e-9 || fabs(k1[4]) > 1e-9;
        int still = fixed_zoom && fabs(cx0 - cx1) < 1e-6 && fabs(cy0 - cy1) < 1e-6;
        int has_fx = c->swirl != 0 || c->hue != 0 || c->sat != 1 || c->bright != 0 || c->contrast != 1 ||
                     c->gray || c->invert || c->pinch != 0 || c->wave_amp != 0 ||
                     c->blur > 0 || c->sharpen > 0 || c->pixelate ||
                     c->mirror || c->edges || c->has_mixer || c->motion_blur > 0;
        double fww = k0[2], fwh = k0[3];
        double k = fmin(RW / fww, RH / fwh);
        int inside = fcx0 - fww / 2 >= -0.5 && fcx1 - fww / 2 >= -0.5 && fcx0 + fww / 2 <= FW + 0.5 &&
                     fcx1 + fww / 2 <= FW + 0.5 && fcy0 - fwh / 2 >= -0.5 && fcy1 - fwh / 2 >= -0.5 &&
                     fcy0 + fwh / 2 <= FH + 0.5 && fcy1 + fwh / 2 <= FH + 0.5;
        int AW = m->w, AH = m->h, fsame = same_size;
        if (!same_size && AW > 0 && AH > 0) {
            double fit = fmin((double)FW / AW, (double)FH / AH), offx = (FW - AW * fit) / 2, offy = (FH - AH * fit) / 2;
            fcx0 = (fcx0 - offx) / fit; fcx1 = (fcx1 - offx) / fit;
            fcy0 = (fcy0 - offy) / fit; fcy1 = (fcy1 - offy) / fit;
            fww /= fit; fwh /= fit; k *= fit;
            FW = AW; FH = AH; fsame = 1;
            double tx = fmax(0.5, 0.02 * fww), ty = fmax(0.5, 0.02 * fwh);
            inside = fcx0 - fww / 2 >= -tx && fcx1 - fww / 2 >= -tx && fcx0 + fww / 2 <= FW + tx &&
                     fcx1 + fww / 2 <= FW + tx && fcy0 - fwh / 2 >= -ty && fcy1 - fwh / 2 >= -ty &&
                     fcy0 + fwh / 2 <= FH + ty && fcy1 + fwh / 2 <= FH + ty;
        }
        if (fixed_zoom && !turned && fsame && (inside || (still && !has_fx))) {
            if (fh) sa(f, ",hflip");
            if (fv) sa(f, ",vflip");
            Sw = even(fww * k); Sh = even(fwh * k);
            if (inside) {
                int cw = (int)lround(fww), chh = (int)lround(fwh);
                if (cw > FW) cw = FW;
                if (chh > FH) chh = FH;
                Str xe = {0}, ye = {0};
                lerp(&xe, fcx0 - cw / 2.0, fcx1 - cw / 2.0, skip, T);
                lerp(&ye, fcy0 - chh / 2.0, fcy1 - chh / 2.0, skip, T);
                sa(f, ",crop=w=%d:h=%d:x='%s':y='%s',scale=%d:%d,setsar=1", cw, chh, xe.s, ye.s, Sw, Sh);
                sfree(&xe); sfree(&ye);
                effects(f, P, c, Sw, Sh, workdir, lbl);
                *ox = (int)lround(c->x * rx + RW / 2.0 - Sw / 2.0);
                *oy = (int)lround(c->y * ry + RH / 2.0 - Sh / 2.0);
            } else {
                double sx0 = Sw / 2.0 - fcx0 * k, sy0 = Sh / 2.0 - fcy0 * k;
                double ax = fmax(0, sx0), ay = fmax(0, sy0);
                double bx = fmin(Sw, sx0 + FW * k), by = fmin(Sh, sy0 + FH * k);
                int vw = even(bx - ax), vh = even(by - ay);
                if (bx - ax < 2 || by - ay < 2) { ax = ay = 0; vw = vh = 2; }
                double qx = (ax - sx0) / k, qy = (ay - sy0) / k, qw = vw / k, qh = vh / k;
                int iqx = (int)floor(qx), iqy = (int)floor(qy), iqw = (int)lround(qw), iqh = (int)lround(qh);
                if (iqw < 1) iqw = 1;
                if (iqh < 1) iqh = 1;
                if (iqx + iqw > FW) iqx = FW - iqw;
                if (iqy + iqh > FH) iqy = FH - iqh;
                if (iqx < 0) iqx = 0;
                if (iqy < 0) iqy = 0;
                sa(f, ",crop=%d:%d:%d:%d,scale=%d:%d,setsar=1", iqw > FW ? FW : iqw, iqh > FH ? FH : iqh, iqx, iqy, vw, vh);
                *ox = (int)lround(c->x * rx + RW / 2.0 - Sw / 2.0 + ax);
                *oy = (int)lround(c->y * ry + RH / 2.0 - Sh / 2.0 + ay);
                Sw = vw; Sh = vh;
            }
            if (c->opacity < 1) sa(f, ",format=rgba,colorchannelmixer=aa=%.4f", c->opacity);
            shadow(f, P, c, &Sw, &Sh, ox, oy, rx, ry, lbl);
            sa(f, ",setpts=PTS+%ld", R);
            *outw = Sw; *outh = Sh;
            return;
        }
        Str ww = {0}, wh = {0}, kx = {0}, cxe = {0}, cye = {0};
        lerp(&ww, k0[2], k1[2], skip, T);
        lerp(&wh, k0[3], k1[3], skip, T);
        sa(&kx, "min(%d/%s,%d/%s)", RW, ww.s, RH, wh.s);
        lerp(&cxe, cx0, cx1, skip, T);
        lerp(&cye, cy0, cy1, skip, T);
        double kk0 = fmin(RW / k0[2], RH / k0[3]);
        Sw = even(k0[2] * kk0); Sh = even(k0[3] * kk0);
        int rot = fabs(k0[4]) > 1e-9 || fabs(k1[4]) > 1e-9;
        int Dw = rot ? even(sqrt((double)Sw * Sw + (double)Sh * Sh) + 4) : Sw, Dh = rot ? Dw : Sh;
        if (same_size) sa(f, ",format=yuva420p");
        else sa(f, ",format=yuva420p,scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black@0,setsar=1",
                SW, SH, SW, SH);
        if (fh) sa(f, ",hflip");
        if (fv) sa(f, ",vflip");
        {
            double am = fmax(fabs(k0[4]), fabs(k1[4])) * M_PI / 180, ca = fabs(cos(am)), sn = fabs(sin(am));
            double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
            double kc[2][4] = {{cx0, cy0, k0[2], k0[3]}, {cx1, cy1, k1[2], k1[3]}};
            for (int q = 0; q < 2; q++) {
                double hx = kc[q][2] / 2 * ca + kc[q][3] / 2 * sn, hy = kc[q][2] / 2 * sn + kc[q][3] / 2 * ca;
                x0 = fmin(x0, kc[q][0] - hx); x1 = fmax(x1, kc[q][0] + hx);
                y0 = fmin(y0, kc[q][1] - hy); y1 = fmax(y1, kc[q][1] + hy);
            }
            int bx = (int)floor(fmax(0, x0 - 2)), by = (int)floor(fmax(0, y0 - 2));
            int bw = ((int)ceil(fmin(SW, x1 + 2)) - bx) & ~1, bh = ((int)ceil(fmin(SH, y1 + 2)) - by) & ~1;
            if (bw >= 4 && bh >= 4 && (double)bw * bh < 0.8 * SW * SH) {
                sa(f, ",crop=%d:%d:%d:%d", bw, bh, bx, by);
                sfree(&cxe); sfree(&cye);
                lerp(&cxe, cx0 - bx, cx1 - bx, skip, T);
                lerp(&cye, cy0 - by, cy1 - by, skip, T);
                SW = bw; SH = bh;
            }
        }
        sa(f, ",scale=w='%d*%s':h='%d*%s':eval=frame", SW, kx.s, SH, kx.s);
        sa(f, "[pc%d];color=c=black@0:s=%dx%d:r=%g:d=%.6f,format=yuva420p[cb%d];[cb%d][pc%d]overlay="
              "x='%d/2-%s*%s':y='%d/2-%s*%s':eval=frame:shortest=1:format=auto",
           lbl, Dw, Dh, fps, N / fps, lbl, lbl, lbl, Dw, cxe.s, kx.s, Dh, cye.s, kx.s);
        if (rot) {
            sa(f, ",rotate=a='");
            lerp(f, k0[4] * M_PI / 180, k1[4] * M_PI / 180, skip, T);
            sa(f, "':ow=iw:oh=ih:c=none,crop=%d:%d", Sw, Sh);
        }
        sa(f, ",setsar=1");
        sfree(&ww); sfree(&wh); sfree(&kx); sfree(&cxe); sfree(&cye);
    } else {
        Sw = RW; Sh = RH;
        Media *m = &P->m[c->media];
        if (m->w > 0 && m->h > 0 && fabs((double)m->w / m->h - (double)RW / RH) < 0.01)
            sa(f, ",scale=%d:%d,setsar=1", RW, RH);
        else
            sa(f, ",scale=%d:%d:force_original_aspect_ratio=decrease,format=yuva420p,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black@0,setsar=1",
               RW, RH, RW, RH);
        if (c->flip & 1) sa(f, ",hflip");
        if (c->flip & 2) sa(f, ",vflip");
    }
    effects(f, P, c, Sw, Sh, workdir, lbl);
    if (c->opacity < 1) sa(f, ",format=rgba,colorchannelmixer=aa=%.4f", c->opacity);
    *ox = (int)lround(c->x * rx + RW / 2.0 - Sw / 2.0);
    *oy = (int)lround(c->y * ry + RH / 2.0 - Sh / 2.0);
    shadow(f, P, c, &Sw, &Sh, ox, oy, rx, ry, lbl);
    sa(f, ",setpts=PTS+%ld", R);
    *outw = Sw; *outh = Sh;
    (void)ln;
}

typedef struct { int media; double ss, t; int loop; } InSpec;

static int add_input(Project *P, const Opt *o, InSpec *ins, int *nins, int media, double in, double need)
{
    Media *m = &P->m[media];
    InSpec *s = &ins[*nins];
    s->media = media; s->ss = -1; s->t = -1; s->loop = 1;
    if (!o->shared && !is_image(m->path)) {
        if (m->dur > 0 && in >= m->dur) in = fmod(in, m->dur);
        s->ss = in; s->t = need + 0.1;
        s->loop = !(m->dur > 0) || in + need > m->dur - 1e-3;
    }
    return (*nins)++;
}

static void build_graph(Project *P, const Opt *o, Clip **vis, int nvis, double t0, double t1, int audio,
                        const char *workdir, Str *f, InSpec *ins, int *nins)
{
    double D = t1 - t0;
    int W = o->W, H = o->H;
    double rx = (double)W / P->W, ry = (double)H / P->H;
    int *loc = malloc(sizeof(int) * (size_t)(P->nm ? P->nm : 1));
    int *vcnt = calloc((size_t)(P->nm ? P->nm : 1), sizeof(int));
    int *acnt = calloc((size_t)(P->nm ? P->nm : 1), sizeof(int));
    int *vseen = calloc((size_t)(P->nm ? P->nm : 1), sizeof(int));
    int *aseen = calloc((size_t)(P->nm ? P->nm : 1), sizeof(int));
    for (int i = 0; i < P->nm; i++) loc[i] = -1;
    *nins = 0;
    double rel, in, ln, skip;
    long R, N;
    double fps = P->fps;

    if (o->shared) {
        for (int i = 0; i < nvis; i++) {
            Clip *c = vis[i];
            if (c->kind != K_VIDEO || !frames(c, t0, t1, fps, &in, &skip, &R, &N)) continue;
            if (loc[c->media] < 0) loc[c->media] = add_input(P, o, ins, nins, c->media, 0, 0);
            vcnt[c->media]++;
        }
        if (audio)
            for (int i = 0; i < P->nc; i++) {
                Clip *c = &P->c[i];
                if (c->kind != K_AUDIO || !cut(c, t0, t1, &rel, &in, &ln, &skip)) continue;
                if (loc[c->media] < 0) loc[c->media] = add_input(P, o, ins, nins, c->media, 0, 0);
                acnt[c->media]++;
            }
    }
    for (int i = 0; i < P->nm && o->shared; i++) {
        if (vcnt[i]) {
            sa(f, "[%d:v]split=%d", loc[i], vcnt[i]);
            for (int k = 0; k < vcnt[i]; k++) sa(f, "[v%d_%d]", i, k);
            sa(f, ";\n");
        }
        if (acnt[i]) {
            sa(f, "[%d:a]asplit=%d", loc[i], acnt[i]);
            for (int k = 0; k < acnt[i]; k++) sa(f, "[a%d_%d]", i, k);
            sa(f, ";\n");
        }
    }

    sa(f, "color=c=%s:s=%dx%d:r=%g:d=%.6f,format=yuv420p[b0];\n", P->bg, W, H, P->fps, D);
    int layer = 0;
    for (int i = 0; i < nvis; i++) {
        Clip *c = vis[i];
        if (!frames(c, t0, t1, fps, &in, &skip, &R, &N)) continue;
        double nd = N / fps;
        ln = nd;
        int L = layer, bw, bh;
        int px = (int)lround(c->x * rx), py = (int)lround(c->y * ry);
        int blended = strcmp(c->blend, "normal") != 0;
        int cw = W, chh = H;
        if (c->kind == K_VIDEO) {
            if (P->m[c->media].dur > 0 && in >= P->m[c->media].dur) in = fmod(in, P->m[c->media].dur);
            if (o->shared) sa(f, "[v%d_%d]", c->media, vseen[c->media]++);
            else {
                sa(f, "[%d:v]", add_input(P, o, ins, nins, c->media, in, (N + 2) / fps * c->speed));
                in = 0;
            }
            video_chain(f, P, o, c, in, ln, R, N, skip, &bw, &bh, &px, &py, L, workdir);
            sa(f, "[l%d];\n", L);
        } else if (c->kind == K_COLOR || c->kind == K_NOISE) {
            int w = even((c->w ? c->w : P->W) * rx), h = even((c->h ? c->h : P->H) * ry);
            if (blended) {
                int x0 = px < 0 ? 0 : px, y0 = py < 0 ? 0 : py;
                int x1 = px + w > W ? W : px + w, y1 = py + h > H ? H : py + h;
                if (x1 - x0 < 2 || y1 - y0 < 2) { sa(f, "[b%d]null[b%d];\n", L, L + 1); layer++; continue; }
                px = x0; py = y0; w = cw = (x1 - x0) & ~1; h = chh = (y1 - y0) & ~1;
            }
            const char *col = c->kind == K_NOISE ? (strcmp(c->color, "black") ? c->color : "0x808080") : c->color;
            sa(f, "color=c=");
            fesc(f, col);
            sa(f, ":s=%dx%d:r=%g:d=%.6f", w, h, P->fps, blended ? D : nd);
            if (c->kind == K_NOISE) sa(f, ",noise=alls=90:allf=t");
            if (blended) sa(f, ",format=gbrp[l%d];\n", L);
            else {
                if (c->opacity < 1) sa(f, ",format=rgba,colorchannelmixer=aa=%.4f", c->opacity);
                sa(f, ",setpts=PTS+%ld[l%d];\n", R, L);
            }
        } else {
            char tf[2300];
            snprintf(tf, sizeof tf, "%s/text_%d.txt", workdir, c->line);
            FILE *t = fopen(tf, "w");
            if (t) { fputs(c->text, t); fclose(t); }
            int px_size = (int)lround(c->size * ry);
            sa(f, "color=c=black@0:s=%dx%d:r=%g:d=%.6f,format=rgba,drawtext=", W, H, P->fps, nd);
            if (P->font[0]) { sa(f, "fontfile="); fesc(f, P->font); sa(f, ":"); }
            sa(f, "textfile="); fesc(f, tf);
            sa(f, ":fontsize=%d:fontcolor=", px_size < 4 ? 4 : px_size);
            fesc(f, c->color);
            if (c->has_tx) sa(f, ":x=%d", (int)lround(c->tx * rx)); else sa(f, ":x=(w-text_w)/2");
            if (c->has_ty) sa(f, ":y=%d", (int)lround(c->ty * ry)); else sa(f, ":y=(h-text_h)/2");
            sa(f, ":borderw=%d:bordercolor=black", px_size / 14 > 1 ? px_size / 14 : 1);
            if (c->opacity < 1) sa(f, ",colorchannelmixer=aa=%.4f", c->opacity);
            sa(f, ",setpts=PTS+%ld[l%d];\n", R, L);
            px = py = 0;
        }
        if (blended)
            sa(f, "[b%d]split[bs%d][bc%d];[bc%d]crop=%d:%d:%d:%d,format=gbrp[g%d];[g%d][l%d]blend=all_mode=%s:"
                  "all_opacity=%.4f,format=yuv420p[bl%d];[bs%d][bl%d]overlay=x=%d:y=%d:"
                  "enable='between(t,%.6f,%.6f)'[b%d];\n",
               L, L, L, L, cw, chh, px, py, L, L, L, c->blend, c->opacity, L, L, L, px, py,
               (R - 0.5) / fps, (R + N - 0.5) / fps, L + 1);
        else
            sa(f, "[b%d][l%d]overlay=x=%d:y=%d:eof_action=pass:repeatlast=0,format=yuv420p[b%d];\n",
               L, L, px, py, L + 1);
        layer++;
    }
    sa(f, "[b%d]format=yuv420p[vout]", layer);

    if (audio) {
        sa(f, ";\n");
        int na = 0;
        for (int i = 0; i < P->nc; i++) {
            Clip *c = &P->c[i];
            if (c->kind != K_AUDIO || !cut(c, t0, t1, &rel, &in, &ln, &skip)) continue;
            if (P->m[c->media].dur > 0 && in >= P->m[c->media].dur) in = fmod(in, P->m[c->media].dur);
            if (o->shared) sa(f, "[a%d_%d]", c->media, aseen[c->media]++);
            else { sa(f, "[%d:a]", add_input(P, o, ins, nins, c->media, in, ln * c->speed)); in = 0; }
            sa(f, "atrim=start=%.6f:duration=%.6f,asetpts=PTS-STARTPTS,aresample=%d,"
                  "aformat=sample_fmts=fltp:channel_layouts=stereo", in, ln * c->speed, P->ar);
            atempo(f, c->speed);
            if (c->pitch) {
                double r = pow(2, c->pitch / 12);
                if (P->rubberband) sa(f, ",rubberband=pitch=%.8f", r);
                else { sa(f, ",asetrate=%.3f,aresample=%d", P->ar * r, P->ar); atempo(f, 1 / r); }
            }
            if (c->vol != 1) sa(f, ",volume=%.4f", c->vol);
            if (c->vib_f > 0) sa(f, ",vibrato=f=%g:d=%g", c->vib_f, c->vib_d);
            if (c->trem_f > 0) sa(f, ",tremolo=f=%g:d=%g", c->trem_f, c->trem_d);
            if (c->chorus) sa(f, ",chorus=0.6:0.9:50|60:0.4|0.32:0.25|0.4:2|1.3");
            if (c->flanger) sa(f, ",flanger");
            if (c->phaser) sa(f, ",aphaser");
            if (c->bass != 0) sa(f, ",bass=g=%g", c->bass);
            if (c->treble != 0) sa(f, ",treble=g=%g", c->treble);
            if (c->lowpass > 0) sa(f, ",lowpass=f=%g", c->lowpass);
            if (c->highpass > 0) sa(f, ",highpass=f=%g", c->highpass);
            if (c->crush > 0) sa(f, ",acrusher=bits=%g:mode=lin:aa=0", c->crush);
            if (c->echo_ms > 0) sa(f, ",aecho=0.8:0.85:%g:%g", c->echo_ms, c->echo_decay);
            if (c->reverb > 0)
                sa(f, ",aecho=0.8:0.9:40|70|110|160:%.3f|%.3f|%.3f|%.3f",
                   0.5 * c->reverb, 0.4 * c->reverb, 0.3 * c->reverb, 0.2 * c->reverb);
            if (c->fadein > 0 || c->fadeout > 0) {
                sa(f, ",volume='1");
                if (c->fadein > 0) sa(f, "*max(0,min(1,(t+%.6f)/%.6f))", skip, c->fadein);
                if (c->fadeout > 0) sa(f, "*max(0,min(1,(%.6f-(t+%.6f))/%.6f))", c->len, skip, c->fadeout);
                sa(f, "':eval=frame");
            }
            sa(f, ",adelay=%ld:all=1[ae%d];\n", lround(rel * 1000), na++);
        }
        sa(f, "anullsrc=r=%d:cl=stereo:d=%.6f[sil];\n[sil]", P->ar, D);
        for (int i = 0; i < na; i++) sa(f, "[ae%d]", i);
        sa(f, "amix=inputs=%d:duration=longest:normalize=0,alimiter=limit=0.95:level=0,atrim=duration=%.6f[aout]",
           na + 1, D);
    }
    sa(f, "\n");
    free(loc); free(vcnt); free(acnt); free(vseen); free(aseen);
}

static void video_args(Str *c, const Opt *o)
{
    const char *v = o->vcodec;
    if (!strcmp(v, "libx264") || !strcmp(v, "libx265"))
        sa(c, " -c:v %s -preset %s -crf %d -pix_fmt yuv420p", v, o->preset, o->crf);
    else if (!strcmp(v, "libvpx-vp9"))
        sa(c, " -c:v %s -crf %d -b:v 0 -pix_fmt yuv420p", v, o->crf);
    else {
        sa(c, " -c:v %s", v);
        if (o->vb) sa(c, " -b:v %s", o->vb);
        else if (strstr(v, "mediacodec") || strstr(v, "nvenc") || strstr(v, "qsv") || strstr(v, "vaapi") ||
                 strstr(v, "videotoolbox"))
            sa(c, " -b:v 8M");
        if (!strstr(v, "prores")) sa(c, " -pix_fmt yuv420p");
    }
}

static void input_args(Str *c, Project *P, InSpec *ins, int n)
{
    for (int i = 0; i < n; i++) {
        Media *m = &P->m[ins[i].media];
        if (is_image(m->path)) sa(c, " -loop 1");
        else {
            if (ins[i].loop) sa(c, " -stream_loop -1");
            if (ins[i].ss >= 0) sa(c, " -threads 1 -thread_queue_size 4 -ss %.6f -t %.6f", ins[i].ss, ins[i].t);
        }
        sa(c, " -i ");
        shq(c, m->path);
    }
}

static int write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "tved: can't write %s: %s\n", path, strerror(errno)); return 0; }
    fputs(text, f);
    fclose(f);
    return 1;
}

static int run(const char *cmd)
{
    int r = system(cmd);
    if (r == -1) return -1;
    return WIFEXITED(r) ? WEXITSTATUS(r) : 128;
}

static Clip **visual_list(Project *P, int *n)
{
    Clip **v = malloc(sizeof(Clip *) * (size_t)(P->nc ? P->nc : 1));
    *n = 0;
    for (int i = 0; i < P->nc; i++) if (P->c[i].kind != K_AUDIO) v[(*n)++] = &P->c[i];
    qsort(v, (size_t)*n, sizeof *v, cmp_vis);
    return v;
}

static int mkdir_p(const char *d)
{
    if (mkdir(d, 0755) == 0 || errno == EEXIST) return 1;
    fprintf(stderr, "tved: can't create %s: %s\n", d, strerror(errno));
    return 0;
}

static int render_frame(Project *P, Opt *o, double t, const char *png)
{
    detect_ffmpeg();
    char work[2100];
    snprintf(work, sizeof work, "%s.tved-tmp", png);
    if (!mkdir_p(work)) return 1;
    int nvis;
    Clip **vis = visual_list(P, &nvis);
    double t0 = floor(t * P->fps + 1e-6) / P->fps, t1 = t0 + 1.0 / P->fps;
    Str g = {0}, cmd = {0};
    InSpec *used = malloc(sizeof(InSpec) * (size_t)(P->nc + P->nm + 1));
    int nused;
    build_graph(P, o, vis, nvis, t0, t1, 0, work, &g, used, &nused);
    char fpath[2300];
    snprintf(fpath, sizeof fpath, "%s/frame.txt", work);
    int rc = 1;
    if (write_file(fpath, g.s)) {
        sa(&cmd, "ffmpeg -y -hide_banner -loglevel error");
        input_args(&cmd, P, used, nused);
        sa(&cmd, g_newfc ? " -/filter_complex " : " -filter_complex_script ");
        shq(&cmd, fpath);
        sa(&cmd, " -map '[vout]' -frames:v 1 -update 1 ");
        shq(&cmd, png);
        if (o->print_only) { printf("%s\n", cmd.s); rc = 0; }
        else {
            rc = run(cmd.s);
            if (rc) fprintf(stderr, "tved: ffmpeg failed (%d). The filter graph is in %s\n", rc, fpath);
            else printf("wrote %s (t=%.3f s)\n", png, t0);
        }
    }
    if (rc == 0 && !o->keep && !o->print_only) {
        Str rm = {0};
        sa(&rm, "rm -rf ");
        shq(&rm, work);
        run(rm.s);
        sfree(&rm);
    }
    sfree(&g); sfree(&cmd); free(used); free(vis);
    return rc;
}

static int render(Project *P, Opt *o)
{
    detect_ffmpeg();
    double end = project_end(P);
    double from = o->from > 0 ? o->from : 0, to = o->to > 0 ? fmin(o->to, end) : end;
    from = floor(from * P->fps + 1e-6) / P->fps;
    to = ceil(to * P->fps - 1e-3) / P->fps;
    if (to - from < 1.0 / P->fps) { fprintf(stderr, "tved: nothing to render (%.3f-%.3f s)\n", from, to); return 1; }
    char work[2100];
    snprintf(work, sizeof work, "%s.parts", o->out);
    if (!mkdir_p(work)) return 1;

    int nvis;
    Clip **vis = visual_list(P, &nvis);
    long tot_fr = lround((to - from) * P->fps);
    long chunk_fr = lround(o->chunk * P->fps);
    if (chunk_fr < 1) chunk_fr = 1;
    int nch = (int)((tot_fr + chunk_fr - 1) / chunk_fr);
    if (nch < 1) nch = 1;
    char **cmds = calloc((size_t)nch, sizeof(char *));
    double *len = calloc((size_t)nch, sizeof(double));
    Str list = {0};
    InSpec *used = malloc(sizeof(InSpec) * (size_t)(P->nc + P->nm + 1));
    int nused;
    for (int k = 0; k < nch; k++) {
        double t0 = from + (double)(k * chunk_fr) / P->fps;
        double t1 = (k == nch - 1) ? to : from + (double)((k + 1) * chunk_fr) / P->fps;
        len[k] = t1 - t0;
        Str g = {0}, c = {0};
        build_graph(P, o, vis, nvis, t0, t1, !o->no_audio, work, &g, used, &nused);
        char fpath[2300], part[2300];
        snprintf(fpath, sizeof fpath, "%s/filter_%03d.txt", work, k + 1);
        snprintf(part, sizeof part, "%s/part_%03d.mp4", work, k + 1);
        if (!write_file(fpath, g.s)) return 1;
        sa(&c, "ffmpeg -y -hide_banner -loglevel error -nostdin");
        input_args(&c, P, used, nused);
        sa(&c, g_newfc ? " -/filter_complex " : " -filter_complex_script ");
        shq(&c, fpath);
        sa(&c, " -map '[vout]'");
        if (!o->no_audio) sa(&c, " -map '[aout]'");
        video_args(&c, o);
        sa(&c, o->no_audio ? " -an" : " -c:a pcm_s16le");
        sa(&c, " -t %.6f ", t1 - t0);
        shq(&c, part);
        cmds[k] = c.s;
        sa(&list, "file 'part_%03d.mp4'\n", k + 1);
        sfree(&g);
    }
    char lpath[2300];
    snprintf(lpath, sizeof lpath, "%s/concat.txt", work);
    write_file(lpath, list.s);
    Str fin = {0};
    sa(&fin, "ffmpeg -y -hide_banner -loglevel error -nostdin -f concat -safe 0 -i ");
    shq(&fin, lpath);
    sa(&fin, " -c:v copy");
    if (o->no_audio) sa(&fin, " -an "); else sa(&fin, " -c:a aac -b:a %s ", o->ab);
    shq(&fin, o->out);

    int rc = 0;
    if (o->print_only) {
        for (int k = 0; k < nch; k++) printf("%s\n", cmds[k]);
        printf("%s\n", fin.s);
    } else {
        printf("rendering %.3f-%.3f s in %d chunk(s) of ~%g s, %dx%d, %s%s%s, %d job(s)\n",
               from, to, nch, o->chunk, o->W, o->H, o->vcodec,
               strncmp(o->vcodec, "lib", 3) ? "" : " ", strncmp(o->vcodec, "lib", 3) ? "" : o->preset, o->jobs);
        double t_start = now_s();
        int next = 0, done = 0, running = 0;
#ifdef _WIN32
        /* No fork() on Windows: render the chunks one after another. */
        (void)running; (void)next;
        for (int k = 0; k < nch && !rc; k++) {
            if (run(cmds[k])) {
                fprintf(stderr, "tved: chunk %d failed. Command:\n%s\n", k + 1, cmds[k]);
                rc = 1;
                break;
            }
            done++;
            double el = now_s() - t_start;
            printf("  chunk %d/%d done  (%.0f s so far)\n", done, nch, el);
            fflush(stdout);
        }
#else
        pid_t *pids = calloc((size_t)o->jobs, sizeof(pid_t));
        int *slot_chunk = calloc((size_t)o->jobs, sizeof(int));
        double secs_done = 0;
        while (done < nch && !rc) {
            while (running < o->jobs && next < nch) {
                int s = 0;
                while (pids[s]) s++;
                pid_t p = fork();
                if (p < 0) { perror("fork"); rc = 1; break; }
                if (p == 0) { int r = run(cmds[next]); _exit(r < 0 ? 127 : r); }
                pids[s] = p; slot_chunk[s] = next; next++; running++;
            }
            int st;
            pid_t p = wait(&st);
            if (p < 0) break;
            for (int s = 0; s < o->jobs; s++) {
                if (pids[s] != p) continue;
                pids[s] = 0; running--; done++;
                int k = slot_chunk[s];
                if (!WIFEXITED(st) || WEXITSTATUS(st)) {
                    fprintf(stderr, "tved: chunk %d failed. Command:\n%s\n", k + 1, cmds[k]);
                    rc = 1;
                } else {
                    secs_done += len[k];
                    double el = now_s() - t_start;
                    double eta = el / secs_done * ((to - from) - secs_done);
                    printf("  chunk %d/%d done  (%.0f%%, %.0f s so far, about %.0f s left)\n", done, nch,
                           100 * secs_done / (to - from), el, eta);
                    fflush(stdout);
                }
            }
        }
        if (rc) for (int s = 0; s < o->jobs; s++) if (pids[s]) { kill(pids[s], SIGTERM); waitpid(pids[s], NULL, 0); }
        free(pids); free(slot_chunk);
#endif
        if (!rc) {
            rc = run(fin.s);
            if (rc) fprintf(stderr, "tved: joining the chunks failed:\n%s\n", fin.s);
            else printf("wrote %s (%.3f s) in %.0f s\n", o->out, to - from, now_s() - t_start);
        }
        if (!rc && !o->keep) {
            Str rm = {0};
#ifdef _WIN32
            sa(&rm, "rmdir /s /q ");
            shq(&rm, work);
#else
            sa(&rm, "rm -rf ");
            shq(&rm, work);
#endif
            run(rm.s);
            sfree(&rm);
        } else if (rc) fprintf(stderr, "tved: the filter graphs and parts are kept in %s\n", work);
    }
    for (int k = 0; k < nch; k++) free(cmds[k]);
    free(cmds); free(len); free(used); free(vis);
    sfree(&list); sfree(&fin);
    return rc;
}

#include <stdint.h>

static const char *G_EVENT = "168d206a-2321-11d2-86b0-00c04f8edb8a";
static const char *G_TAKE = "168d206d-2321-11d2-86b0-00c04f8edb8a";
static const char *G_TRACK = "4d6c0749-2316-11d2-86b0-00c04f8edb8a";
static const char *G_MEDIA = "b28f2d5d-230f-11d2-86af-00c04f8edb8a";
static const uint8_t SOLID_GEN[16] = {0xfc,0x0d,0xdd,0xd9,0x4f,0x27,0xa7,0x45,0xb8,0x74,0x3d,0x2b,0xcf,0xa6,0x1f,0xe9};
static const uint8_t TEXT_GEN[16] = {0x9d,0x78,0xe8,0x0f,0x47,0x0c,0x2a,0x44,0xaf,0xb0,0x0d,0xaf,0x97,0x66,0x93,0x17};
static const uint8_t NOISE_NAME[6] = {0xce,0x30,0xa4,0x30,0xba,0x30};
static const uint8_t MEDIA_ID_MARK[12] = {0xff,0xff,0xff,0xff,0,0,0,0,1,0,0,0};
static const uint8_t PRESET_MARK[12] = {0x0b,0,0,0,0x06,0x01,0,0,1,0,0,0};
static const char *FX_BW = "e87674d5-e8f2-11d1-9aa9-00a0c99b12c5";

/* VEGAS 3.0 video effect CLSIDs and the tved effect applied for them.
 * All CLSIDs below were confirmed present in the installed VEGAS 3.0 binaries.
 * The parameter values inside the .veg effect blocks are NOT decoded yet, so
 * conservative defaults are used (and noted in the imported project). */
static const char *veg_fx_name(const char *plugin)
{
    /* mapped by tved */
    if (!strcmp(plugin, FX_BW))                                   return "Black and White";
    if (!strcmp(plugin, "c3062be7-e69d-11d1-9aa9-00a0c99b12c5")) return "Invert";
    if (!strcmp(plugin, "9f96f056-9ebd-4880-b120-1292f7faff29")) return "Mirror";
    if (!strcmp(plugin, "b3a8c4cf-e5ad-4b2f-a603-2f0fcb3b546e")) return "Swirl";
    if (!strcmp(plugin, "ec1a2314-0c38-11d2-9aac-00a0c99b12c5")) return "Wave";
    if (!strcmp(plugin, "1485b954-eb62-11d1-9aa9-00a0c99b12c5")) return "Gaussian Blur";
    if (!strcmp(plugin, "b1da9c5d-cf1a-11d1-9aa7-00a0c99b12c5")) return "Quick Blur";
    if (!strcmp(plugin, "aca1ea91-96f5-4295-b78e-87e8c44ded77")) return "Quick Blur";
    if (!strcmp(plugin, "ecfe0463-09e4-11d2-9aab-00a0c99b12c5")) return "Sharpen";
    if (!strcmp(plugin, "9f5dfb77-d09a-11d1-9aa7-00a0c99b12c5")) return "Pixelate";
    /* known VEGAS 3.0 effects that tved does not map yet */
    if (!strcmp(plugin, "b432972d-e08d-11d2-bf8a-006097c9ebf7")) return "HSL Adjust";
    if (!strcmp(plugin, "ec9c4a02-e360-11d1-9aa9-00a0c99b12c5")) return "Brightness and Contrast";
    if (!strcmp(plugin, "e87674d3-e8f2-11d1-9aa9-00a0c99b12c5")) return "Levels";
    if (!strcmp(plugin, "15ece6bb-9321-40ee-a654-9b48146eb2e1")) return "Black and White (alt)";
    if (!strcmp(plugin, "ed4cf668-e9a7-11d1-9aa9-00a0c99b12c5")) return "Add Noise";
    if (!strcmp(plugin, "7f21572f-453a-11d3-80a7-00c04f60c0fa")) return "Sepia";
    if (!strcmp(plugin, "c3062be8-e69d-11d1-9aa9-00a0c99b12c5")) return "Threshold";
    if (!strcmp(plugin, "1d734f6d-5b7b-4de9-a000-9587a6f1850b")) return "Invert (alt)";
    if (!strcmp(plugin, "a4f42967-1e7c-4cf3-a7dd-840cd0a5599e")) return "Broadcast Colors";
    if (!strcmp(plugin, "0786eb45-c120-11d2-a52f-00c04f8edc2d")) return "Chroma Keyer";
    if (!strcmp(plugin, "99aff570-6f9a-11d3-a105-00c04f6b803e")) return "Mask Generator";
    if (!strcmp(plugin, "b1da9c61-cf1a-11d1-9aa7-00a0c99b12c5")) return "Median";
    if (!strcmp(plugin, "03eebbf5-007d-11d2-9aa9-00a0c99b12c5")) return "Min and Max";
    if (!strcmp(plugin, "5b934f21-5251-11d2-95cc-00c04f8edc2d")) return "Additive Dissolve";
    if (!strcmp(plugin, "a6c9ef42-1467-47be-8dff-0fc2fec07502")) return "Dissolve";
    if (!strcmp(plugin, "a09106d0-5344-11d2-95cc-00c04f8edc2d")) return "Linear Wipe";
    if (!strcmp(plugin, "af87b431-d301-11d2-8305-00c04f68f454")) return "Clock Wipe";
    if (!strcmp(plugin, "b3b78e01-d147-11d2-8305-00c04f68f454")) return "Barndoor";
    if (!strcmp(plugin, "f611a8e3-d63c-11d2-8305-00c04f68f454")) return "Push";
    if (!strcmp(plugin, "f611a8e5-d63c-11d2-8305-00c04f68f454")) return "Zoom";
    if (!strcmp(plugin, "f611a8e7-d63c-11d2-8305-00c04f68f454")) return "Squeeze";
    if (!strcmp(plugin, "b520e402-3dee-11d3-afd4-00c04f6b807e")) return "Iris";
    if (!strcmp(plugin, "d76643c7-95bd-4519-9718-4115c692ea7d")) return "Cookie Cutter";
    if (!strcmp(plugin, "2869bb94-4971-4ccc-94ca-743666a85938")) return "Timecode";
    if (!strcmp(plugin, "c55ddaf9-b236-11d2-bad4-00c04f8edc09")) return "Test Pattern";
    if (!strcmp(plugin, "b95592d6-8a2e-11d2-95f4-00c04f8edc2d")) return "Text";
    if (!strcmp(plugin, "d9dd0dfc-274f-45a7-b874-3d2bcfa61fe9")) return "Solid Color";
    return NULL;
}

static int veg_fx_map(const char *plugin, double p0, int has_p0, char *out, size_t n)
{
    if (!strcmp(plugin, FX_BW)) {
        double amt = has_p0 ? fmax(0, fmin(1, p0)) : 1;
        if (amt >= 0.999) snprintf(out, n, "gray=1");
        else snprintf(out, n, "sat=%.4f", 1 - amt);
        return 1;
    }
    if (!strcmp(plugin, "c3062be7-e69d-11d1-9aa9-00a0c99b12c5")) { snprintf(out, n, "invert=1"); return 1; }
    if (!strcmp(plugin, "9f96f056-9ebd-4880-b120-1292f7faff29")) { snprintf(out, n, "mirror=left"); return 1; }
    if (!strcmp(plugin, "b3a8c4cf-e5ad-4b2f-a603-2f0fcb3b546e")) { snprintf(out, n, "swirl=30,1"); return 1; }
    if (!strcmp(plugin, "ec1a2314-0c38-11d2-9aac-00a0c99b12c5")) { snprintf(out, n, "wave=6 wavelength=48"); return 1; }
    if (!strcmp(plugin, "1485b954-eb62-11d1-9aa9-00a0c99b12c5")) { snprintf(out, n, "blur=2"); return 1; }
    if (!strcmp(plugin, "b1da9c5d-cf1a-11d1-9aa7-00a0c99b12c5")) { snprintf(out, n, "blur=1"); return 1; }
    if (!strcmp(plugin, "aca1ea91-96f5-4295-b78e-87e8c44ded77")) { snprintf(out, n, "blur=1"); return 1; }
    if (!strcmp(plugin, "ecfe0463-09e4-11d2-9aab-00a0c99b12c5")) { snprintf(out, n, "sharpen=1"); return 1; }
    if (!strcmp(plugin, "9f5dfb77-d09a-11d1-9aa7-00a0c99b12c5")) { snprintf(out, n, "pixelate=8"); return 1; }
    return 0;
}

typedef struct { double t, w, h, cx, cy, rot; } VKey;
typedef struct { char plugin[40]; char preset[256]; double p0; int has_p0; } VFx;
typedef struct { int type; long id; char name[128]; double rgba[4]; char text[1024]; int size; } VGen;

typedef struct {
    int track, kind;
    double start, length, offset, rate, pitch;
    int has_mid, gen;

    /* NOTE: `pitch` above belongs to tved's own text format. The VEGAS 4.0+
     * take-pitch chunk (b66a95ce) is intentionally NOT imported. */
    long media_id;
    char name[512];
    char orig[512];
    VKey *pc; int npc, pcw, pch;
    VFx *fx; int nfx;
    int seq;
} VEv;

typedef struct { int has; unsigned a; int b; int plug; } VComp;

typedef struct {
    const uint8_t *d; size_t n;
    double tu;
    VEv *ev; int nev;
    VComp comp[512];
    VGen *gen; int ngen;
    char (*mname)[512]; char (*mpath)[2048]; int nmedia;
    int proj_w, proj_h; double proj_fps;
    int cur; size_t scope_lo, scope_hi; int have_scope;
} Veg;

static uint64_t rd64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; i--) v = v << 8 | p[i]; return v; }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static double rdd(const uint8_t *p) { uint64_t v = rd64(p); double d; memcpy(&d, &v, 8); return d; }
static float rdf(const uint8_t *p) { uint32_t v = rd32(p); float f; memcpy(&f, &v, 4); return f; }

static void guid_str(const uint8_t *b, char out[37])
{
    snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}

static const uint8_t *mem_find(const uint8_t *h, size_t hn, const uint8_t *n, size_t nn)
{
    if (nn == 0 || hn < nn) return NULL;
    for (size_t i = 0; i + nn <= hn; i++)
        if (h[i] == n[0] && !memcmp(h + i, n, nn)) return h + i;
    return NULL;
}

static void u16_to_utf8(const uint8_t *p, size_t nbytes, char *out, size_t outsz)
{
    size_t o = 0;
    for (size_t i = 0; i + 1 < nbytes; i += 2) {
        uint32_t c = (uint32_t)p[i] | (uint32_t)p[i + 1] << 8;
        if (c == 0) break;
        if (c >= 0xd800 && c <= 0xdbff && i + 3 < nbytes) {
            uint32_t c2 = (uint32_t)p[i + 2] | (uint32_t)p[i + 3] << 8;
            if (c2 >= 0xdc00 && c2 <= 0xdfff) { c = 0x10000 + ((c - 0xd800) << 10) + (c2 - 0xdc00); i += 2; }
            else continue;
        } else if (c >= 0xd800 && c <= 0xdfff) continue;
        char buf[4]; int k;
        if (c < 0x80) { buf[0] = (char)c; k = 1; }
        else if (c < 0x800) { buf[0] = (char)(0xc0 | c >> 6); buf[1] = (char)(0x80 | (c & 63)); k = 2; }
        else if (c < 0x10000) { buf[0] = (char)(0xe0 | c >> 12); buf[1] = (char)(0x80 | (c >> 6 & 63)); buf[2] = (char)(0x80 | (c & 63)); k = 3; }
        else { buf[0] = (char)(0xf0 | c >> 18); buf[1] = (char)(0x80 | (c >> 12 & 63)); buf[2] = (char)(0x80 | (c >> 6 & 63)); buf[3] = (char)(0x80 | (c & 63)); k = 4; }
        if (o + (size_t)k + 1 > outsz) break;
        memcpy(out + o, buf, (size_t)k); o += (size_t)k;
    }
    out[o] = 0;
}

static void rstrip_ws(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, strlen(s + i) + 1);
}

typedef int (*chunk_fn)(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx);
static void kids(Veg *V, size_t off, size_t end, chunk_fn fn, void *ctx)
{
    while (off + 24 <= end) {
        uint64_t sz = rd64(V->d + off + 16);
        if (sz < 24 || off + sz > end) break;
        char g[37];
        guid_str(V->d + off, g);
        int isl = !memcmp(V->d + off, "riff", 4) || !memcmp(V->d + off, "list", 4);
        if (fn(V, g, off, (size_t)sz, isl, ctx)) return;
        off += (size_t)((sz + 7) & ~(uint64_t)7);
    }
}

typedef struct { size_t o[512], sz[512]; int n; } TrackList;
static int first_kid_is_track(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx)
{
    (void)V; (void)o; (void)sz; (void)isl;
    *(int *)ctx = !strcmp(g, G_TRACK);
    return 1;
}
static int find_tracks_cb(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx);
static void find_tracks(Veg *V, size_t off, size_t end, TrackList *T) { kids(V, off, end, find_tracks_cb, T); }
static int find_tracks_cb(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx)
{
    (void)g;
    TrackList *T = ctx;
    if (!isl) return 0;
    int is = 0;
    kids(V, o + 40, o + sz, first_kid_is_track, &is);
    if (is) { if (T->n < 512) { T->o[T->n] = o; T->sz[T->n] = sz; T->n++; } }
    else find_tracks(V, o + 40, o + sz, T);
    return 0;
}

typedef struct { int ti; size_t lo, hi; } CollectCtx;
static int collect_cb(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx);
static void collect(Veg *V, size_t off, size_t end, int ti)
{
    CollectCtx c = { ti, off, end };
    kids(V, off, end, collect_cb, &c);
}
static int collect_cb(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx)
{
    CollectCtx *C = ctx;
    const uint8_t *b = V->d + o + 24;
    size_t bl = sz - 24;
    VEv *cur = V->cur >= 0 ? &V->ev[V->cur] : NULL;
    if (!strcmp(g, G_EVENT) && bl >= 72) {
        V->ev = xrealloc(V->ev, sizeof(VEv) * (size_t)(V->nev + 1));
        VEv *e = &V->ev[V->nev];
        memset(e, 0, sizeof *e);
        e->track = C->ti; e->gen = -1; e->seq = V->nev;
        e->start = (double)rd64(b + 16) / V->tu;
        e->length = (double)rd64(b + 24) / V->tu;
        e->rate = rdd(b + 40);
        e->kind = b[71] == 0x20 ? 0 : b[71] == 0x30 ? 1 : 2;
        V->cur = V->nev++;
        V->scope_lo = C->lo; V->scope_hi = C->hi; V->have_scope = 1;
    } else if (!strcmp(g, G_TAKE) && cur && bl >= 60) {
        /* VEGAS 3.0 take chunk: dword at +0 is the offset of the UTF-16 name.
         * (The name is NOT at a fixed +42 offset; that layout does not occur in
         * VEGAS 3.0 projects and was removed.) */
        cur->offset = (double)rd64(b + 16) / V->tu;
        cur->media_id = rd32(b + 36); cur->has_mid = 1;
        uint32_t noff = rd32(b + 0);
        if (noff >= 40 && noff < bl)
            u16_to_utf8(b + noff, bl - noff, cur->name, sizeof cur->name);
        rstrip_ws(cur->name);
        } else if (!strncmp(g, "884bacff", 8) && cur) {
        int n = 0;
        VKey k[64];
        for (size_t p = 0; p + 8 <= bl && n < 64; ) {
            const uint8_t *hit = mem_find(b + p, bl - p, (const uint8_t *)"POSK", 4);
            if (!hit) break;
            size_t q = (size_t)(hit - b);
            if (q + 8 > bl) break;
            uint32_t s2 = rd32(b + q + 4);
            const uint8_t *pl = b + q + 8;
            size_t avail = bl - q - 8;
            if (s2 >= 80 && avail >= 80) {
                k[n].t = (double)(int64_t)rd64(pl) / V->tu;
                k[n].w = rdd(pl + 20); k[n].h = rdd(pl + 28); k[n].cx = rdd(pl + 36); k[n].cy = rdd(pl + 44);
                k[n].rot = rdd(pl + 52);
                n++;
            }
            p = q + 4;
        }
        if (n) {
            free(cur->pc);
            cur->pc = malloc(sizeof(VKey) * (size_t)n);
            memcpy(cur->pc, k, sizeof(VKey) * (size_t)n);
            cur->npc = n;
            if (bl >= 72) {
                uint32_t fw = rd32(b + 64), fh = rd32(b + 68);
                if (fw >= 16 && fw <= 16384 && fh >= 16 && fh <= 16384) { cur->pcw = (int)fw; cur->pch = (int)fh; }
            }
        }
    } else if (!strncmp(g, "1af0e4e6", 8) && cur && V->have_scope && o >= V->scope_lo && o < V->scope_hi && bl >= 0x38) {
        cur->fx = xrealloc(cur->fx, sizeof(VFx) * (size_t)(cur->nfx + 1));
        VFx *f = &cur->fx[cur->nfx++];
        memset(f, 0, sizeof *f);
        guid_str(b + 4, f->plugin);
        uint32_t n = rd32(b + 0x34);
        if (n > 0 && n < 400 && 0x38 + n <= bl) {
            u16_to_utf8(b + 0x38, n, f->preset, sizeof f->preset);
            if (0x38 + n + 8 <= bl) { f->p0 = rdd(b + 0x38 + n); f->has_p0 = 1; }
        }
    } else if (!strncmp(g, "69d46c29", 8) && bl >= 0x84 && C->ti < 512) {
        VComp *cp = &V->comp[C->ti];
        cp->has = 1; cp->a = rd32(b + 0x60); cp->b = (int)rd32(b + 0x64); cp->plug = cp->b == -1;
    }
    if (isl) collect(V, o + 40, o + sz, C->ti);
    return 0;
}

static void rtf_text(const char *rtf, VGen *g)
{
    const char *fs = strstr(rtf, "\\fs");
    g->size = 56;
    const char *body = rtf;
    if (fs && isdigit((unsigned char)fs[3])) {
        g->size = atoi(fs + 3);
        body = fs + 3;
        while (isdigit((unsigned char)*body)) body++;
        if (*body == ' ' || *body == '\t' || *body == '\r' || *body == '\n') body++;
    }
    Str out = {0}, line = {0};
    for (const char *p = body; *p; ) {
        if (*p == '\\' && !strncmp(p, "\\par", 4) && !isalpha((unsigned char)p[4])) {
            rstrip_ws(line.s ? line.s : (char *)"");
            if (line.s && line.s[0]) { if (out.n) sa(&out, "\n"); sa(&out, "%s", line.s); }
            sfree(&line);
            p += 4;
            if (*p == ' ') p++;
            continue;
        }
        if (*p == '\\' && p[1] == '\'' && isxdigit((unsigned char)p[2]) && isxdigit((unsigned char)p[3])) {
            char hx[3] = {p[2], p[3], 0};
            int v = (int)strtol(hx, NULL, 16);
            sa(&line, "%c", v < 128 ? v : '?');
            p += 4; continue;
        }
        if (*p == '\\' && p[1] == 'u' && (isdigit((unsigned char)p[2]) || p[2] == '-')) {
            long v = strtol(p + 2, (char **)&p, 10);
            if (*p == '?') p++;
            uint8_t u[2] = {(uint8_t)(v & 255), (uint8_t)((v >> 8) & 255)};
            char tmp[8];
            u16_to_utf8(u, 2, tmp, sizeof tmp);
            sa(&line, "%s", tmp);
            continue;
        }
        if (*p == '\\' && isalpha((unsigned char)p[1])) {
            p++;
            while (isalpha((unsigned char)*p)) p++;
            if (*p == '-') p++;
            while (isdigit((unsigned char)*p)) p++;
            if (*p == ' ') p++;
            continue;
        }
        if (*p == '{' || *p == '}' || *p == '\r' || *p == '\n') { p++; continue; }
        sa(&line, "%c", *p++);
    }
    if (line.s) { rstrip_ws(line.s); if (line.s[0]) { if (out.n) sa(&out, "\n"); sa(&out, "%s", line.s); } }
    snprintf(g->text, sizeof g->text, "%s", out.s ? out.s : "");
    sfree(&out); sfree(&line);
}

static int media_cb(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx);
static int media_cb(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx)
{
    (void)ctx;
    if (!strcmp(g, G_MEDIA)) {
        const uint8_t *b = V->d + o + 24;
        size_t bl = sz - 24;
        const uint8_t *m = mem_find(b, bl, MEDIA_ID_MARK, 12);
        if (m && bl >= 0x200 && (size_t)(m - b) + 16 <= bl) {
            VGen G;
            memset(&G, 0, sizeof G);
            G.id = rd32(m + 12);
            if (mem_find(b, bl, SOLID_GEN, 16)) {
                const uint8_t *j = mem_find(b, bl, PRESET_MARK, 12);
                if (j && (size_t)(j - b) + 16 <= bl) {
                    uint32_t n = rd32(j + 12);
                    if ((size_t)(j - b) + 32 + n <= bl) {
                        u16_to_utf8(j + 16, n, G.name, sizeof G.name);
                        double bb = rdf(j + 16 + n), gg = rdf(j + 20 + n), rr = rdf(j + 24 + n), aa = rdf(j + 28 + n);
                        G.rgba[0] = rr; G.rgba[1] = gg; G.rgba[2] = bb; G.rgba[3] = aa; G.type = 1;
                    }
                }
            } else if (mem_find(b, bl, TEXT_GEN, 16)) {
                const uint8_t *j = mem_find(b, bl, (const uint8_t *)"{\\rtf", 5);
                if (j) {
                    size_t k = (size_t)(j - b), e = k;
                    while (e < bl && b[e]) e++;
                    char *rtf = malloc(e - k + 1);
                    memcpy(rtf, j, e - k); rtf[e - k] = 0;
                    rtf_text(rtf, &G);
                    free(rtf);
                    G.type = 2;
                }
            } else if (mem_find(b, bl, NOISE_NAME, 6)) G.type = 3;
            if (G.type) {
                V->gen = xrealloc(V->gen, sizeof(VGen) * (size_t)(V->ngen + 1));
                V->gen[V->ngen++] = G;
            }
        }
    }
    if (isl) kids(V, o + 40, o + sz, media_cb, NULL);
    return 0;
}

static const char *MEDIA_EXTS[] = {"mp4", "mov", "mkv", "avi", "wmv", "m4v", "mpg", "mpeg", "mts", "m2ts", "wav", "mp3",
                                   "m4a", "aac", "flac", "ogg", "wma", "png", "jpg", "jpeg", "bmp", "gif", NULL};
static void add_media(Veg *V, const char *path)
{
    const char *base = strrchr(path, '\\');
    base = base ? base + 1 : path;
    char stem[512];
    snprintf(stem, sizeof stem, "%.511s", base);
    char *dot = strrchr(stem, '.');
    if (dot) *dot = 0;
    for (int i = 0; i < V->nmedia; i++) if (!strcmp(V->mname[i], stem)) return;
    V->mname = xrealloc(V->mname, sizeof *V->mname * (size_t)(V->nmedia + 1));
    V->mpath = xrealloc(V->mpath, sizeof *V->mpath * (size_t)(V->nmedia + 1));
    snprintf(V->mname[V->nmedia], 512, "%s", stem);
    snprintf(V->mpath[V->nmedia], 2048, "%s", path);
    V->nmedia++;
}
static void paths_in(Veg *V, const char *s)
{
    size_t n = strlen(s);
    for (size_t i = 0; i + 3 < n; i++) {
        if (!isalpha((unsigned char)s[i]) || s[i + 1] != ':' || s[i + 2] != '\\') continue;
        for (size_t j = i + 3; j < n; j++) {
            if (s[j] != '.') continue;
            for (int x = 0; MEDIA_EXTS[x]; x++) {
                size_t L = strlen(MEDIA_EXTS[x]);
                if (j + 1 + L <= n && !strncasecmp(s + j + 1, MEDIA_EXTS[x], L)) {
                    char path[2048];
                    snprintf(path, sizeof path, "%.*s", (int)(j + 1 + L - i), s + i);
                    add_media(V, path);
                    i = j + L;
                    goto next;
                }
            }
        }
        next:;
    }
}
static int u16_allowed(uint32_t c) { return (c >= 0x20 && c <= 0x7e) || (c >= 0x3000 && c <= 0x9fff) || (c >= 0xff01 && c <= 0xff5e); }
static void scan_media_paths(Veg *V)
{
    for (size_t i = 0; i < V->n; ) {
        size_t j = i;
        while (j < V->n && V->d[j] >= 0x20 && V->d[j] <= 0x7e) j++;
        if (j - i >= 4) {
            char *s = malloc(j - i + 1);
            memcpy(s, V->d + i, j - i); s[j - i] = 0;
            if (strstr(s, ":\\")) paths_in(V, s);
            free(s);
        }
        i = j + 1;
    }
    for (int ph = 0; ph < 2; ph++) {
        for (size_t i = (size_t)ph; i + 1 < V->n; ) {
            size_t j = i;
            while (j + 1 < V->n && u16_allowed((uint32_t)V->d[j] | (uint32_t)V->d[j + 1] << 8)) j += 2;
            if ((j - i) / 2 >= 4) {
                size_t cap = (j - i) / 2 * 3 + 1;
                char *s = malloc(cap);
                u16_to_utf8(V->d + i, j - i, s, cap);
                if (strstr(s, ":\\")) paths_in(V, s);
                free(s);
            }
            i = j + 2;
        }
    }
}

static int settings_cb(Veg *V, const char *g, size_t o, size_t sz, int isl, void *ctx)
{
    int *done = ctx;
    if (*done) return 1;
    if (!strncmp(g, "b28f2d5a", 8) && !isl) {
        const uint8_t *b = V->d + o + 24;
        size_t bl = sz - 24;
        if (bl >= 24) { double f = rdd(b + 16); if (f >= 1 && f <= 240) V->proj_fps = f; }
        for (size_t k = 0; k + 12 <= bl; k += 2) {
            uint32_t w = rd32(b + k), h = rd32(b + k + 4), tag = rd32(b + k + 8);
            if (tag == 0x1c && w >= 16 && w <= 16384 && h >= 16 && h <= 16384 && !(w & 1) && !(h & 1)) {
                V->proj_w = (int)w; V->proj_h = (int)h; break;
            }
        }
        *done = 1;
        return 1;
    }
    if (isl) kids(V, o + 40, o + sz, settings_cb, ctx);
    return *done;
}

static int load_veg(Veg *V, const char *file, double tu)
{
    memset(V, 0, sizeof *V);
    V->tu = tu; V->cur = -1;
    FILE *f = fopen(file, "rb");
    if (!f) { fprintf(stderr, "tved: can't open %s: %s\n", file, strerror(errno)); return 0; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)(n > 0 ? n : 1));
    if (n <= 0 || fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d); fprintf(stderr, "tved: can't read %s\n", file); return 0; }
    fclose(f);
    V->d = d; V->n = (size_t)n;
    if (V->n < 24 || memcmp(d, "riff", 4)) fprintf(stderr, "tved: warning: %s doesn't look like a Vegas project\n", file);
    int done = 0;
    kids(V, 0, V->n, settings_cb, &done);
    TrackList T = {0};
    find_tracks(V, 0, V->n, &T);
    for (int t = 0; t < T.n; t++) {
        V->cur = -1; V->have_scope = 0;
        collect(V, T.o[t] + 40, T.o[t] + T.sz[t], t);
    }
    kids(V, 0, V->n, media_cb, NULL);
    for (int i = 0; i < V->nev; i++) {
        VEv *e = &V->ev[i];
        if (e->kind != 1 || !e->has_mid) continue;
        for (int g = 0; g < V->ngen; g++) if (V->gen[g].id == e->media_id) { e->gen = g; break; }
    }
    scan_media_paths(V);
    return 1;
}

typedef struct {
    const char *media_dir, *all_media, *font, *coord;
    char *media_over[64]; int nmedia_over;
    char *skip_audio[64]; int nskip;
    char *repl_m[64], *repl_a[64];
    int blend_trk[64]; char blend_mode[64][16]; int nblend;
    int size_w, size_h, ar, no_audio, no_video, no_pancrop, no_speed, no_cutoff, last_in_front,
        no_rubberband, no_generators, no_fx, quiet;
    double fps, limit, src_offset, tu;
} VegOpt;

static const char *VIDEO_EXTS[] = {".mp4", ".mov", ".mp4", ".avi", ".wmv", ".m4v", ".mpg", ".mpeg", ".mts", ".m2ts",
                                   ".webm", ".3gp", ".ts", ".flv",
                                   ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff", ".webp", NULL};
static const char *AUDIO_EXTS[] = {".wav", ".mp3", ".m4a", ".aac", ".flac", ".ogg", ".wma", ".opus", NULL};

static int has_ext(const char *p, const char **list)
{
    for (int i = 0; list[i]; i++) if (ends_with_ci(p, list[i])) return 1;
    return 0;
}

static double pyround(double v) { return nearbyint(v); }

static void abs_path(const char *in, char *out, size_t n)
{
    if (in[0] == '~' && getenv("HOME")) { snprintf(out, n, "%s%s", getenv("HOME"), in + 1); return; }
    if (in[0] == '/' || (isalpha((unsigned char)in[0]) && in[1] == ':') || (in[0] == '\\' && in[1] == '\\')) {
        snprintf(out, n, "%s", in);
        return;
    }
    char cwd[1024];
    if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
    snprintf(out, n, "%.1023s/%.1000s", cwd, in[0] == '.' && in[1] == '/' ? in + 2 : in);
}

static int ff_has_stream(const char *path, char kind)
{
    Str c = {0};
    sa(&c, "ffprobe -v error -select_streams %c -show_entries stream=index -of csv=p=0 ", kind);
    shq(&c, path);
    sa(&c, " 2>/dev/null");
    FILE *f = popen(c.s, "r");
    sfree(&c);
    if (!f) return 1;
    char line[64];
    int any = 0;
    while (fgets(line, sizeof line, f)) if (line[0] >= '0' && line[0] <= '9') any = 1;
    int rc = pclose(f);
    return rc != 0 ? 1 : any;
}

static int path_of(Veg *V, const char *name)
{
    for (int i = 0; i < V->nmedia; i++) if (!strcmp(V->mname[i], name)) return i;
    return -1;
}

static int cmp_start_track(const void *a, const void *b)
{
    const VEv *x = *(VEv *const *)a, *y = *(VEv *const *)b;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    if (x->track != y->track) return x->track - y->track;
    return x->seq - y->seq;
}

static VegOpt *g_vo_sort;
static int cmp_vid_order(const void *a, const void *b)
{
    const VEv *x = *(VEv *const *)a, *y = *(VEv *const *)b;
    int kx = g_vo_sort->last_in_front ? x->track : -x->track, ky = g_vo_sort->last_in_front ? y->track : -y->track;
    if (kx != ky) return kx < ky ? -1 : 1;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    return x->seq - y->seq;
}
static int cmp_track_start(const void *a, const void *b)
{
    const VEv *x = *(VEv *const *)a, *y = *(VEv *const *)b;
    if (x->track != y->track) return x->track - y->track;
    if (x->start != y->start) return x->start < y->start ? -1 : 1;
    return x->seq - y->seq;
}

static void track_motion(Veg *V, VegOpt *O, VEv *e, int W, int H, double *sx, double *sy, int *fh, int *fv,
                         double *cx, double *cy)
{
    /* VEGAS 4.0+ track motion is intentionally not supported (VEGAS 3 only). */
    (void)V; (void)O; (void)e;
    *sx = *sy = 1; *fh = *fv = 0; *cx = W / 2.0; *cy = H / 2.0;
}

static const char *default_blend_of(Veg *V, VEv *e)
{
    VComp *c = e->track < 512 ? &V->comp[e->track] : NULL;
    if (!c || !c->has) return "normal";
    if (c->plug) return "hide";
    return c->a == 1 ? "addition" : c->a == 2 ? "subtract" : "normal";
}

static void quote_tved(Str *b, const char *s)
{
    sa(b, "\"");
    for (; *s; s++) {
        if (*s == '\\') sa(b, "\\\\");
        else if (*s == '"') sa(b, "\\\"");
        else if (*s == '\n') sa(b, "\\n");
        else sa(b, "%c", *s);
    }
    sa(b, "\"");
}

static const char *media_name_for(char (**paths)[2048], char (**names)[128], int *nm, const char *path)
{
    for (int i = 0; i < *nm; i++) if (!strcmp((*paths)[i], path)) return (*names)[i];
    const char *s = strrchr(path, '/');
    s = s ? s + 1 : path;
    const char *dot = strrchr(s, '.');
    int len = dot ? (int)(dot - s) : (int)strlen(s), o = 0, under = 0;
    char b[128];
    for (int i = 0; i < len && o < 120; i++) {
        char ch = s[i];
        if (isalnum((unsigned char)ch) || ch == '-' || ch == '_') { b[o++] = ch; under = 0; }
        else if (!under) { b[o++] = '_'; under = 1; }
    }
    b[o] = 0;
    while (o && b[o - 1] == '_') b[--o] = 0;
    char *st = b;
    while (*st == '_') st++;
    if (!*st) st = (char *)"media";
    char c[128];
    snprintf(c, sizeof c, "%s", st);
    for (int k = 2;; k++) {
        int dup = 0;
        for (int i = 0; i < *nm; i++) if (!strcmp((*names)[i], c)) dup = 1;
        if (!dup) break;
        snprintf(c, sizeof c, "%.100s_%d", st, k);
    }
    *paths = xrealloc(*paths, sizeof **paths * (size_t)(*nm + 1));
    *names = xrealloc(*names, sizeof **names * (size_t)(*nm + 1));
    snprintf((*paths)[*nm], 2048, "%s", path);
    snprintf((*names)[*nm], 128, "%s", c);
    return (*names)[(*nm)++];
}

typedef struct { char key[300]; int n; } Count;
static void count_add(Count **c, int *n, const char *key)
{
    for (int i = 0; i < *n; i++) if (!strcmp((*c)[i].key, key)) { (*c)[i].n++; return; }
    *c = xrealloc(*c, sizeof(Count) * (size_t)(*n + 1));
    snprintf((*c)[*n].key, sizeof (*c)[*n].key, "%s", key);
    (*c)[(*n)++].n = 1;
}

static char *veg_to_tved(const char *vegfile, VegOpt *O)
{
    Veg V;
    if (!load_veg(&V, vegfile, O->tu)) return NULL;
    int W = O->size_w ? O->size_w : (V.proj_w ? V.proj_w : 1280);
    int H = O->size_h ? O->size_h : (V.proj_h ? V.proj_h : 720);
    double fps = O->fps > 0 ? O->fps : (V.proj_fps > 0 ? V.proj_fps : 25.0);
    int ar = O->ar ? O->ar : 44100;

    for (int i = 0; i < V.nmedia; i++) {
        if (O->media_dir) {
            const char *b1 = strrchr(V.mpath[i], '\\'), *b2 = strrchr(V.mpath[i], '/');
            const char *base = b1 > b2 ? b1 + 1 : b2 ? b2 + 1 : V.mpath[i];
            char tmp[2048];
            snprintf(tmp, sizeof tmp, "%.1000s/%.1000s", O->media_dir, base);
            snprintf(V.mpath[i], 2048, "%s", tmp);
        }
    }
    for (int i = 0; i < O->nmedia_over; i++) {
        char *eq = strchr(O->media_over[i], '=');
        if (!eq) { fprintf(stderr, "tved: --media needs NAME=FILE: %s\n", O->media_over[i]); return NULL; }
        *eq = 0;
        int k = path_of(&V, O->media_over[i]);
        if (k < 0) {
            V.mname = xrealloc(V.mname, sizeof *V.mname * (size_t)(V.nmedia + 1));
            V.mpath = xrealloc(V.mpath, sizeof *V.mpath * (size_t)(V.nmedia + 1));
            k = V.nmedia++;
            snprintf(V.mname[k], 512, "%s", O->media_over[i]);
        }
        snprintf(V.mpath[k], 2048, "%s", eq + 1);
        *eq = '=';
    }
    for (int i = 0; i < V.nmedia; i++) {
        char tmp[2048];
        abs_path(V.mpath[i], tmp, sizeof tmp);
        snprintf(V.mpath[i], 2048, "%s", tmp);
    }

    VEv **vids = malloc(sizeof(VEv *) * (size_t)(V.nev + 1)), **auds = malloc(sizeof(VEv *) * (size_t)(V.nev + 1));
    int nv = 0, na = 0;
    Count *skipped = NULL; int nsk = 0;
    for (int i = 0; i < V.nev; i++) {
        VEv *e = &V.ev[i];
        if (O->limit > 0 && e->start >= O->limit) continue;
        int mi = path_of(&V, e->name);
        if (e->kind == 1 && e->gen >= 0 && mi < 0) {
            if (!O->no_video && !O->no_generators) vids[nv++] = e;
            else count_add(&skipped, &nsk, e->name);
        } else if (e->kind == 1 && mi >= 0 && has_ext(V.mpath[mi], VIDEO_EXTS)) {
            if (!O->no_video) vids[nv++] = e;
        } else if (e->kind == 0 && mi >= 0 && (has_ext(V.mpath[mi], VIDEO_EXTS) || has_ext(V.mpath[mi], AUDIO_EXTS))) {
            int skip = O->no_audio;
            for (int s = 0; s < O->nskip; s++) if (!strcmp(O->skip_audio[s], e->name)) skip = 1;
            if (!skip) auds[na++] = e;
        } else count_add(&skipped, &nsk, e->name[0] ? e->name : "(no source)");
    }
    if (!nv && !na) { fprintf(stderr, "tved: no usable clips found in %s\n", vegfile); return NULL; }

    char all_media[2048] = "";
    if (O->all_media) {
        abs_path(O->all_media, all_media, sizeof all_media);
        if (access(all_media, R_OK)) { fprintf(stderr, "tved: replacement file not found: %s\n", all_media); return NULL; }
    }
    Str listing = {0};
    for (int pass = 0; pass < 2; pass++) {
        VEv **grp = pass ? auds : vids;
        int *ng = pass ? &na : &nv;
        char **repl = pass ? O->repl_a : O->repl_m;
        const char *label = pass ? "audio" : "video", letter = pass ? 'a' : 'm';
        VEv **srt = malloc(sizeof(VEv *) * (size_t)(*ng + 1));
        memcpy(srt, grp, sizeof(VEv *) * (size_t)*ng);
        qsort(srt, (size_t)*ng, sizeof *srt, cmp_start_track);
        char (*order)[512] = malloc(512 * (size_t)(*ng + 1));
        int no = 0;
        for (int i = 0; i < *ng; i++) {
            if (srt[i]->gen >= 0) continue;
            int seen = 0;
            for (int k = 0; k < no; k++) if (!strcmp(order[k], srt[i]->name)) seen = 1;
            if (!seen) snprintf(order[no++], 512, "%s", srt[i]->name);
        }
        free(srt);
        int any_repl = 0;
        for (int k = 0; k < 64; k++) if (repl[k]) {
            any_repl = 1;
            if (k + 1 > no) {
                fprintf(stderr, "tved: -%c%d: the project has only %d %s source(s):", letter, k + 1, no, label);
                for (int q = 0; q < no; q++) fprintf(stderr, " %c%d=\"%s\"", letter, q + 1, order[q]);
                fprintf(stderr, "\n");
                return NULL;
            }
        }
        if (!no) {
            if (any_repl && !O->quiet) printf("note: -%cN given but there are no %s sources to replace\n", letter, label);
            free(order);
            continue;
        }
        char (*src)[2048] = malloc(2048 * (size_t)no);
        int *drop = calloc((size_t)no, sizeof(int));
        for (int k = 0; k < no; k++) {
            char nw[2048] = "";
            if (k < 64 && repl[k]) {
                abs_path(repl[k], nw, sizeof nw);
                if (access(nw, R_OK)) { fprintf(stderr, "tved: replacement file not found: %s\n", nw); return NULL; }
            } else if (all_media[0]) snprintf(nw, sizeof nw, "%s", all_media);
            if (nw[0] && !ff_has_stream(nw, pass ? 'a' : 'v')) {
                fprintf(stderr, "tved: warning: %s has no %s stream; leaving out %s source %c%d (\"%s\")\n",
                        nw, label, label, letter, k + 1, order[k]);
                drop[k] = 1;
            }
            int mi = path_of(&V, order[k]);
            snprintf(src[k], 2048, "%s", nw[0] ? nw : (mi >= 0 ? V.mpath[mi] : order[k]));
            sa(&listing, "  %s %c%d: \"%s\" -> %s%s\n", label, letter, k + 1, order[k], src[k],
               !nw[0] ? "  (original)" : drop[k] ? "  (no such stream, skipped)" : "");
        }
        int w = 0;
        for (int i = 0; i < *ng; i++) {
            VEv *e = grp[i];
            if (e->gen >= 0) { grp[w++] = e; continue; }
            int k;
            for (k = 0; k < no; k++) if (!strcmp(order[k], e->name)) break;
            if (k < no && drop[k]) continue;
            snprintf(e->orig, sizeof e->orig, "%s", e->name);
            if (k < no) snprintf(e->name, sizeof e->name, "%.511s", src[k]);
            grp[w++] = e;
        }
        *ng = w;
        free(order); free(src); free(drop);
    }
    if (!nv && !na) { fprintf(stderr, "tved: no usable clips left\n"); return NULL; }
    if (!O->quiet) {
        for (int i = 0; i < nv + na; i++) {
            VEv *e = i < nv ? vids[i] : auds[i - nv];
            if (e->gen >= 0 || !access(e->name, R_OK)) continue;
            int dup = 0;
            for (int j = 0; j < i; j++) { VEv *x = j < nv ? vids[j] : auds[j - nv]; if (x->gen < 0 && !strcmp(x->name, e->name)) dup = 1; }
            if (!dup) fprintf(stderr, "tved: warning: media file not found: %s (use --media-dir, --media or -m1/-a1)\n", e->name);
        }
    }
    if (O->no_speed)
        for (int i = 0; i < nv + na; i++) {
            VEv *e = i < nv ? vids[i] : auds[i - nv];
            if (e->rate > 0) e->offset *= e->rate;
            e->rate = 1;
        }
    if (!O->no_cutoff)
        for (int pass = 0; pass < 2; pass++) {
            VEv **grp = pass ? auds : vids;
            int ng = pass ? na : nv;
            VEv **s = malloc(sizeof(VEv *) * (size_t)(ng + 1));
            memcpy(s, grp, sizeof(VEv *) * (size_t)ng);
            qsort(s, (size_t)ng, sizeof *s, cmp_track_start);
            for (int i = 0; i + 1 < ng; i++)
                if (s[i]->track == s[i + 1]->track && s[i]->start + s[i]->length > s[i + 1]->start + 1e-6)
                    s[i]->length = fmax(0, s[i + 1]->start - s[i]->start);
            free(s);
        }
    double total = 0;
    for (int i = 0; i < nv + na; i++) { VEv *e = i < nv ? vids[i] : auds[i - nv]; total = fmax(total, e->start + e->length); }
    if (O->limit > 0) total = fmin(total, O->limit);
    total = ceil(total * fps - 1e-6) / fps;
    g_vo_sort = O;
    qsort(vids, (size_t)nv, sizeof *vids, cmp_vid_order);
    qsort(auds, (size_t)na, sizeof *auds, cmp_start_track);

    int maxtrack = 0;
    for (int i = 0; i < nv; i++) if (vids[i]->track > maxtrack) maxtrack = vids[i]->track;
    char (*mpaths)[2048] = NULL, (*mnames)[128] = NULL;
    int nm = 0;
    Str lines = {0}, alines = {0};
    Count *fxdone = NULL, *fxskip = NULL; int nfd = 0, nfs = 0;

    for (int i = 0; i < nv; i++) {
        VEv *e = vids[i];
        if (e->length <= 0.0005 || e->start >= total - 1e-6) continue;
        int t = O->last_in_front ? e->track + 1 : maxtrack - e->track + 1;
        double sxm, sym, tcx, tcy; int tfh, tfv;
        track_motion(&V, O, e, W, H, &sxm, &sym, &tfh, &tfv, &tcx, &tcy);
        Str fxo = {0};
        for (int k = 0; k < e->nfx && !O->no_fx; k++) {
            VFx *f = &e->fx[k];
            char em[256];
            const char *fxn = veg_fx_name(f->plugin);
            if (e->gen < 0 && fxn && veg_fx_map(f->plugin, f->p0, f->has_p0, em, sizeof em)) {
                sa(&fxo, " %s", em);
                count_add(&fxdone, &nfd, fxn);
            } else {
                char key[300];
                snprintf(key, sizeof key, "'%s' (%.8s)", f->preset, f->plugin);
                count_add(&fxskip, &nfs, key);
            }
        }
        if (e->gen >= 0) {
            VGen *g = &V.gen[e->gen];
            const char *mode = default_blend_of(&V, e);
            for (int k = 0; k < O->nblend; k++) if (O->blend_trk[k] == e->track + 1) mode = O->blend_mode[k];
            if (!strcmp(mode, "hide")) {
                sa(&lines, "# hidden %s layer on Vegas track %d (plugin compositing): %.6f %.6f\n",
                   g->type == 1 ? "solid" : g->type == 2 ? "text" : "noise", e->track + 1, e->start, e->length);
                sfree(&fxo);
                continue;
            }
            Str bl = {0};
            if (strcmp(mode, "normal")) sa(&bl, " blend=%s", mode);
            if (g->type == 1 || g->type == 3) {
                double bw = W, bh = H;
                if (e->npc && !O->no_pancrop && fabs(e->pc[0].w) >= 1 && fabs(e->pc[0].h) >= 1) {
                    double k = fmin(W / fabs(e->pc[0].w), H / fabs(e->pc[0].h));
                    bw = fabs(e->pc[0].w) * k; bh = fabs(e->pc[0].h) * k;
                }
                bw *= sxm; bh *= sym;
                double x0 = fmax(0, pyround(tcx - bw / 2)), y0 = fmax(0, pyround(tcy - bh / 2));
                double x1 = fmin(W, pyround(tcx + bw / 2)), y1 = fmin(H, pyround(tcy + bh / 2));
                if (x1 - x0 < 2 || y1 - y0 < 2) { sfree(&bl); sfree(&fxo); continue; }
                int rw = ((int)(x1 - x0)) / 2 * 2, rh = ((int)(y1 - y0)) / 2 * 2;
                if (!(x0 == 0 && y0 == 0 && rw == W && rh == H)) sa(&bl, " x=%d y=%d w=%d h=%d", (int)x0, (int)y0, rw, rh);
            }
            if (g->type == 1) {
                double c[4];
                for (int k = 0; k < 4; k++) c[k] = fmax(0, fmin(1, g->rgba[k]));
                sa(&lines, "color %d %.6f %.6f #%02x%02x%02x", t, e->start, e->length,
                   (int)pyround(c[0] * 255), (int)pyround(c[1] * 255), (int)pyround(c[2] * 255));
                if (c[3] < 0.999) sa(&lines, " opacity=%.3f", c[3]);
                sa(&lines, "%s   # %s\n", bl.s ? bl.s : "", g->name);
            } else if (g->type == 3) {
                sa(&lines, "noise %d %.6f %.6f%s   # approximated\n", t, e->start, e->length, bl.s ? bl.s : "");
            } else {
                int px = (int)pyround(g->size / 2.0 * H / 360);
                sa(&lines, "text %d %.6f %.6f ", t, e->start, e->length);
                quote_tved(&lines, g->text);
                sa(&lines, " size=%d color=white\n", px < 8 ? 8 : px);
            }
            sfree(&bl); sfree(&fxo);
            continue;
        }
        double rate = e->rate > 0 ? e->rate : 1.0;
        const char *mn;
        mn = media_name_for(&mpaths, &mnames, &nm, e->name);
        sa(&lines, "video %d %.6f %.6f %s in=%.6f", t, e->start, e->length, mn, O->src_offset + e->offset * rate);
        if (fabs(rate - 1) > 1e-9) sa(&lines, " speed=%.6f", rate);
        int fh = tfh, fv = tfv;
        int haspc = e->npc && !O->no_pancrop &&
                    fmin(fmin(fabs(e->pc[0].w), fabs(e->pc[0].h)), fmin(fabs(e->pc[e->npc - 1].w), fabs(e->pc[e->npc - 1].h))) >= 1;
        if (haspc) {
            VKey *k0 = &e->pc[0], *k1 = &e->pc[e->npc - 1];
            int SW = 848, SH = 480;
            if (O->coord) sscanf(O->coord, "%dx%d", &SW, &SH);
            else if (e->pcw) { SW = e->pcw; SH = e->pch; }
            fh = (k0->w < 0) != tfh; fv = (k0->h < 0) != tfv;
            sa(&lines, " src=%dx%d win=%.4f,%.4f,%.4f,%.4f,%.4f", SW, SH, k0->cx, k0->cy, fabs(k0->w), fabs(k0->h), k0->rot * 180 / M_PI);
            if (e->npc > 1)
                sa(&lines, " win2=%.4f,%.4f,%.4f,%.4f,%.4f wint=%.6f", k1->cx, k1->cy, fabs(k1->w), fabs(k1->h),
                   k1->rot * 180 / M_PI, fmax(k1->t, 1e-3));
        }
        if (fh || fv) sa(&lines, " flip=%s", fh && !fv ? "h" : fv && !fh ? "v" : "hv");
        double rw = W * sxm, rh = H * sym, rx = tcx - rw / 2, ry = tcy - rh / 2;
        if (fabs(rx) > 0.5 || fabs(ry) > 0.5 || fabs(rw - W) > 0.5 || fabs(rh - H) > 0.5)
            sa(&lines, " x=%d y=%d w=%d h=%d", (int)pyround(rx), (int)pyround(ry), (int)pyround(rw), (int)pyround(rh));
        if (fxo.s) sa(&lines, "%s", fxo.s);
        sa(&lines, "\n");
        sfree(&fxo);
    }
    for (int i = 0; i < na; i++) {
        VEv *e = auds[i];
        if (e->length <= 0.0005 || e->start >= total - 1e-6) continue;
        /* VEGAS 3.0 stores an audio event pitch ratio at event+40. The event
         * length is unaffected by it (verified against the genuine pitch-test
         * projects), so it maps to tved's length-preserving pitch effect. */
        double prate = e->rate > 0 ? e->rate : 1.0;
        const char *mn;
        mn = media_name_for(&mpaths, &mnames, &nm, e->name);
        sa(&alines, "audio %d %.6f %.6f %s in=%.6f", e->track + 1, e->start, e->length, mn, O->src_offset + e->offset);
        if (fabs(prate - 1) > 1e-9) sa(&alines, " pitch=%.4f", 12.0 * log2(prate));
        sa(&alines, "\n");
    }
    Str out = {0};
    const char *vb = strrchr(vegfile, '/');
    sa(&out, "# imported by tved from %s\n", vb ? vb + 1 : vegfile);
    sa(&out, "# edit freely; `tved check` validates, `tved frame FILE TIME out.png` previews a frame\n");
    sa(&out, "size %dx%d\nfps %g\nrate %d\npitch %s\nlength %.6f\n", W, H, fps, ar, O->no_rubberband ? "resample" : "rubberband", total);
    if (O->font) { char fp[2048]; abs_path(O->font, fp, sizeof fp); sa(&out, "font "); quote_tved(&out, fp); sa(&out, "\n"); }
    sa(&out, "\n");
    for (int i = 0; i < nm; i++) { sa(&out, "media %s ", mnames[i]); quote_tved(&out, mpaths[i]); sa(&out, "\n"); }
    sa(&out, "\n# video (higher track = drawn on top)\n%s\n# audio\n%s", lines.s ? lines.s : "", alines.s ? alines.s : "");

    if (!O->quiet) {
        printf("%s: %dx%d, %g fps, %.3f s, %d video + %d audio clips\n", vb ? vb + 1 : vegfile, W, H, fps, total, nv, na);
        if (listing.s) printf("sources:\n%s", listing.s);
        for (int i = 0; i < nfd; i++) printf("Vegas effects copied: %s on %d clip(s)\n", fxdone[i].key, fxdone[i].n);
        for (int i = 0; i < nfs; i++) printf("Vegas effects NOT copied yet: %s on %d clip(s)\n", fxskip[i].key, fxskip[i].n);
        if (nsk) {
            printf("not rebuilt (no media file / generator):");
            for (int i = 0; i < nsk; i++) printf(" %s x%d%s", skipped[i].key, skipped[i].n, i + 1 < nsk ? "," : "");
            printf("\n");
        }
    }
    free(vids); free(auds); free(mpaths); free(mnames); free(skipped); free(fxdone); free(fxskip);
    sfree(&lines); sfree(&alines); sfree(&listing);
    return out.s;
}

static int pull_veg_opts(int argc, char **argv, int from, VegOpt *O)
{
    memset(O, 0, sizeof *O);
    O->tu = 1e7;
    int w = from;
    for (int i = from; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        int num;
        char letter;
#define TAKE() do { if (!v) { fprintf(stderr, "tved: %s needs a value\n", a); exit(1); } i++; } while (0)
        if (sscanf(a, "-%c%d", &letter, &num) == 2 && (letter == 'm' || letter == 'a') && num >= 1 && num <= 64 &&
            strspn(a + 2, "0123456789") == strlen(a + 2)) {
            TAKE();
            (letter == 'm' ? O->repl_m : O->repl_a)[num - 1] = argv[i];
        }
        else if (!strcmp(a, "--media-dir")) { TAKE(); O->media_dir = argv[i]; }
        else if (!strcmp(a, "--media")) { TAKE(); if (O->nmedia_over < 64) O->media_over[O->nmedia_over++] = argv[i]; }
        else if (!strncmp(a, "--skip-audio=", 13)) { if (O->nskip < 64) O->skip_audio[O->nskip++] = (char *)a + 13; }
        else if (!strcmp(a, "--skip-audio")) { TAKE(); if (O->nskip < 64) O->skip_audio[O->nskip++] = argv[i]; }
        else if (!strcmp(a, "--all-media")) { TAKE(); O->all_media = argv[i]; }
        else if (!strcmp(a, "--font")) { TAKE(); O->font = argv[i]; }
        else if (!strcmp(a, "--coord")) { TAKE(); O->coord = argv[i]; }
        else if (!strcmp(a, "--size")) { TAKE(); if (sscanf(argv[i], "%dx%d", &O->size_w, &O->size_h) != 2) { fprintf(stderr, "tved: --size WxH\n"); exit(1); } O->size_w &= ~1; O->size_h &= ~1; }
        else if (!strcmp(a, "--fps")) { TAKE(); O->fps = atof(argv[i]); }
        else if (!strcmp(a, "--ar")) { TAKE(); O->ar = atoi(argv[i]); }
        else if (!strcmp(a, "--limit")) { TAKE(); O->limit = atof(argv[i]); }
        else if (!strcmp(a, "--src-offset")) { TAKE(); O->src_offset = atof(argv[i]); }
        else if (!strcmp(a, "--time-unit")) { TAKE(); O->tu = atof(argv[i]); if (O->tu <= 0) O->tu = 1e7; }
        else if (!strcmp(a, "--blend")) {
            TAKE();
            char *eq = strchr(argv[i], '=');
            if (!eq || O->nblend >= 64) { fprintf(stderr, "tved: --blend TRACK=MODE\n"); exit(1); }
            O->blend_trk[O->nblend] = atoi(argv[i]);
            snprintf(O->blend_mode[O->nblend++], 16, "%s", eq + 1);
        }
        else if (!strcmp(a, "--no-video")) O->no_video = 1;
        else if (!strcmp(a, "--no-pancrop")) O->no_pancrop = 1;
        else if (!strcmp(a, "--no-speed")) O->no_speed = 1;
        else if (!strcmp(a, "--no-cutoff")) O->no_cutoff = 1;
        else if (!strcmp(a, "--last-in-front")) O->last_in_front = 1;
        else if (!strcmp(a, "--no-rubberband")) O->no_rubberband = 1;
        else if (!strcmp(a, "--no-generators")) O->no_generators = 1;
        else if (!strcmp(a, "--no-fx")) O->no_fx = 1;
        else {
            if (!strcmp(a, "--no-audio")) O->no_audio = 1;
            argv[w++] = argv[i];
            continue;
        }
#undef TAKE
    }
    return w;
}

static int veg_info(const char *file, double tu)
{
    Veg V;
    if (!load_veg(&V, file, tu)) return 1;
    printf("%s\n  project: %dx%d, %g fps\n  sources:\n", file, V.proj_w, V.proj_h, V.proj_fps);
    for (int i = 0; i < V.nmedia; i++) printf("    %-36s %s\n", V.mname[i], V.mpath[i]);
    int maxt = -1;
    for (int i = 0; i < V.nev; i++) if (V.ev[i].track > maxt) maxt = V.ev[i].track;
    printf("  tracks (first = in front in Vegas):\n");
    for (int t = 0; t <= maxt; t++) {
        int n = 0, npc = 0, nfx = 0, kind = -1; double s = 1e18, e2 = 0;
        char name[512] = "";
        for (int i = 0; i < V.nev; i++) {
            VEv *e = &V.ev[i];
            if (e->track != t) continue;
            n++; kind = e->kind; s = fmin(s, e->start); e2 = fmax(e2, e->start + e->length);
            if (e->npc) npc++;
            nfx += e->nfx;
            if (!name[0]) snprintf(name, sizeof name, "%s", e->gen >= 0 ? (V.gen[e->gen].type == 1 ? "(solid color)" : V.gen[e->gen].type == 2 ? "(text)" : "(noise)") : e->name);
        }
        if (!n) continue;
        printf("    %2d %-5s %4d clips  %8.3f-%8.3f s  %-28.28s", t + 1, kind == 0 ? "audio" : kind == 1 ? "video" : "?", n, s, e2, name);
        if (npc) printf("  pan/crop %d", npc);
        if (t < 512 && V.comp[t].has && (V.comp[t].a || V.comp[t].plug)) printf("  composite %u%s", V.comp[t].a, V.comp[t].plug ? "+plugin" : "");
        if (nfx) printf("  effects %d", nfx);
        printf("\n");
    }
    if (V.ngen) {
        printf("  generators:\n");
        for (int g = 0; g < V.ngen; g++) {
            VGen *G = &V.gen[g];
            if (G->type == 1) printf("    solid '%s' rgba %.2f %.2f %.2f %.2f\n", G->name, G->rgba[0], G->rgba[1], G->rgba[2], G->rgba[3]);
            else if (G->type == 2) printf("    text \"%s\" size %d\n", G->text, G->size);
            else printf("    noise texture\n");
        }
    }
    int fx = 0;
    for (int i = 0; i < V.nev; i++) fx += V.ev[i].nfx;
    if (fx) {
        printf("  clip effects:\n");
        for (int i = 0; i < V.nev; i++)
            for (int k = 0; k < V.ev[i].nfx; k++)
                { const char *fxname = veg_fx_name(V.ev[i].fx[k].plugin);
                  char em[256];
                  int mapped = fxname && veg_fx_map(V.ev[i].fx[k].plugin, V.ev[i].fx[k].p0,
                                                    V.ev[i].fx[k].has_p0, em, sizeof em);
                  printf("    track %d at %.3f s: %s%s'%s'%s\n", V.ev[i].track + 1, V.ev[i].start,
                         fxname ? fxname : V.ev[i].fx[k].plugin,
                         fxname ? " " : "", V.ev[i].fx[k].preset,
                         mapped ? "" : (fxname ? "  [VEGAS 3.0 effect, not mapped by tved yet]"
                                               : "  [unknown/4.0+ effect - skipped]")); }
    }
    return 0;
}

static int load_veg_project(Project *P, const char *vegfile, VegOpt *O, char *tmp, size_t tmpn)
{
    char *text = veg_to_tved(vegfile, O);
    if (!text) return 0;
    const char *td = getenv("TMPDIR");
    snprintf(tmp, tmpn, "%s/tved-import-%ld.tved", td && td[0] ? td : ".", (long)getpid());
    if (!write_file(tmp, text)) { free(text); return 0; }
    free(text);
    int ok = load_project(P, tmp);
    return ok;
}

static const char *EXAMPLE =
"# tved project. One setting or one clip per line; '# ' starts a comment.\n"
"size 1280x720\n"
"fps 25\n"
"rate 44100\n"
"pitch resample\n"
"media clip  clip.mp4\n"
"media song  song.mp3\n"
"av    1  0    2     clip  in=1.5\n";

static void usage(void)
{
    puts("tved - the OVV3 engine: text-driven video editor (renders with ffmpeg)\n"
         "  tved new      PROJECT\n"
         "  tved check    PROJECT\n"
         "  tved timeline PROJECT [WIDTH]\n"
         "  tved frame    PROJECT TIME OUT.png\n"
         "  tved render   PROJECT -o OUT.mp4 [options]\n"
         "  tved import   PROJECT.veg [-o OUT.tved] [--media-dir DIR] [--no-fx]\n"
         "  tved veginfo  PROJECT.veg\n"
         "  tved version\n"
         "\nVEGAS 3.0 projects only; VEGAS 4.0+ features are not supported.");
}

static int parse_opts(Opt *o, Project *P, int argc, char **argv, int i)
{
    memset(o, 0, sizeof *o);
    o->vcodec = "libx264"; o->preset = "veryfast"; o->crf = 18; o->ab = "192k"; o->chunk = 2; o->jobs = 1;
    o->shared = 1;
    o->W = P->W; o->H = P->H;
    int preview = 0;
    for (; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
#define NEEDV() do { if (!v) { fprintf(stderr, "tved: %s needs a value\n", a); return 0; } i++; } while (0)
        if (!strcmp(a, "-o")) { NEEDV(); o->out = v; }
        else if (!strcmp(a, "--from")) { NEEDV(); if (!parse_time(v, &o->from)) goto bad; }
        else if (!strcmp(a, "--to")) { NEEDV(); if (!parse_time(v, &o->to)) goto bad; }
        else if (!strcmp(a, "--size")) {
            NEEDV(); int w, h; char x;
            if (sscanf(v, "%d%c%d", &w, &x, &h) != 3 || w < 16 || h < 16) goto bad;
            o->W = w & ~1; o->H = h & ~1; o->scale_given = 1;
        }
        else if (!strcmp(a, "--preview")) preview = 1;
        else if (!strcmp(a, "--preset")) {
            NEEDV();
            static char p[32];
            int n = 0;
            for (const char *s = v; *s && n < 31; s++) if (!isspace((unsigned char)*s) && *s != '-' && *s != '_') p[n++] = (char)tolower((unsigned char)*s);
            p[n] = 0;
            if (!strcmp(p, "normal") || !strcmp(p, "default")) strcpy(p, "medium");
            const char *ok[] = {"ultrafast","superfast","veryfast","faster","fast","medium","slow","slower","veryslow","placebo",NULL};
            int good = 0;
            for (int k = 0; ok[k]; k++) if (!strcmp(p, ok[k])) good = 1;
            if (!good) { fprintf(stderr, "tved: --preset '%s'\n", v); return 0; }
            o->preset = p;
        }
        else if (!strcmp(a, "--crf")) { NEEDV(); double d; if (!parse_num(v, &d) || d < 0 || d > 63) goto bad; o->crf = (int)d; }
        else if (!strcmp(a, "-c:v") || !strcmp(a, "--vcodec")) { NEEDV(); o->vcodec = v; }
        else if (!strcmp(a, "--vb")) { NEEDV(); o->vb = v; }
        else if (!strcmp(a, "--ab")) { NEEDV(); o->ab = v; }
        else if (!strcmp(a, "--chunk")) { NEEDV(); if (!parse_num(v, &o->chunk) || o->chunk < 0.5) goto bad; }
        else if (!strcmp(a, "-j")) { NEEDV(); double d; if (!parse_num(v, &d) || d < 1 || d > 16) goto bad; o->jobs = (int)d; }
        else if (!strcmp(a, "--no-audio")) o->no_audio = 1;
        else if (!strcmp(a, "--shared")) o->shared = 1;
        else if (!strcmp(a, "--seek")) o->shared = 0;
        else if (!strcmp(a, "--keep")) o->keep = 1;
        else if (!strcmp(a, "--print")) o->print_only = 1;
        else { fprintf(stderr, "tved: unknown option %s\n", a); return 0; }
        continue;
bad:
        fprintf(stderr, "tved: bad value for %s: '%s'\n", a, v);
        return 0;
#undef NEEDV
    }
    if (preview) {
        if (!o->scale_given) { o->W = (P->W / 2) & ~1; o->H = (P->H / 2) & ~1; }
        o->preset = "ultrafast";
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2 || !strcmp(argv[1], "help") || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        usage();
        return argc < 2;
    }
    const char *cmd = argv[1];
    if (!strcmp(cmd, "version") || !strcmp(cmd, "--version")) {
        puts("tved 1.0 (OVV3 engine, VEGAS 3.0 import)");
        return 0;
    }
    if (!strcmp(cmd, "new")) {
        if (argc != 3) { fprintf(stderr, "usage: tved new PROJECT\n"); return 1; }
        if (access(argv[2], F_OK) == 0) { fprintf(stderr, "tved: %s already exists\n", argv[2]); return 1; }
        if (!write_file(argv[2], EXAMPLE)) return 1;
        printf("wrote %s\n", argv[2]);
        return 0;
    }
    if (argc < 3) { usage(); return 1; }
    if (!strcmp(cmd, "veginfo")) {
        double tu = 1e7;
        for (int i = 3; i + 1 < argc; i++) if (!strcmp(argv[i], "--time-unit")) tu = atof(argv[i + 1]);
        return veg_info(argv[2], tu > 0 ? tu : 1e7);
    }
    if (!strcmp(cmd, "import")) {
        VegOpt VO;
        argc = pull_veg_opts(argc, argv, 3, &VO);
        const char *out = NULL;
        for (int i = 3; i < argc; i++) {
            if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
            else if (!strcmp(argv[i], "--no-audio")) ;
            else { fprintf(stderr, "tved: unknown option for import: %s\n", argv[i]); return 1; }
        }
        char def[2100];
        if (!out) {
            snprintf(def, sizeof def, "%s", argv[2]);
            char *dot = strrchr(def, '.');
            if (dot && strchr(dot, '/') == NULL) *dot = 0;
            strcat(def, ".tved");
            out = def;
        }
        char *text = veg_to_tved(argv[2], &VO);
        if (!text) return 1;
        int okw = write_file(out, text);
        free(text);
        if (okw) printf("wrote %s\n", out);
        return okw ? 0 : 1;
    }
    Project P;
    int ok;
    char vegtmp[2300] = "";
    if (ends_with_ci(argv[2], ".veg")) {
        VegOpt VO;
        int from = !strcmp(cmd, "frame") ? 5 : 3;
        if (from > argc) from = argc;
        argc = pull_veg_opts(argc, argv, from, &VO);
        ok = load_veg_project(&P, argv[2], &VO, vegtmp, sizeof vegtmp);
        if (vegtmp[0]) unlink(vegtmp);
        if (!ok && !P.nc && !P.errors) return 1;
    } else ok = load_project(&P, argv[2]);

    if (!strcmp(cmd, "check")) {
        deep_check(&P, 1);
        if (P.nc) print_table(&P);
        printf("\n%d error(s), %d warning(s)\n", P.errors, P.warnings);
        return P.errors ? 1 : 0;
    }
    if (!strcmp(cmd, "timeline")) {
        if (!ok) return 1;
        int w = argc > 3 ? atoi(argv[3]) : 0;
        if (w <= 0) { const char *c = getenv("COLUMNS"); w = c ? atoi(c) : 80; }
        draw_timeline(&P, w);
        return 0;
    }
    if (!strcmp(cmd, "frame")) {
        if (argc < 5) { fprintf(stderr, "usage: tved frame PROJECT TIME OUT.png [--size WxH]\n"); return 1; }
        double t;
        if (!parse_time(argv[3], &t) || t < 0) { fprintf(stderr, "tved: bad time '%s'\n", argv[3]); return 1; }
        if (!ok) return 1;
        if (t >= project_end(&P)) {
            fprintf(stderr, "tved: %.3f s is after the end of the project (%.3f s)\n", t, project_end(&P));
            return 1;
        }
        deep_check(&P, 0);
        if (P.errors) return 1;
        Opt o;
        if (!parse_opts(&o, &P, argc, argv, 5)) return 1;
        return render_frame(&P, &o, t, argv[4]);
    }
    if (!strcmp(cmd, "render")) {
        Opt o;
        if (!parse_opts(&o, &P, argc, argv, 3)) return 1;
        if (!o.out) { fprintf(stderr, "tved: render needs -o OUT.mp4\n"); return 1; }
        if (!ok) return 1;
        deep_check(&P, 0);
        if (P.errors) { fprintf(stderr, "tved: fix the errors above first\n"); return 1; }
        return render(&P, &o);
    }
    fprintf(stderr, "tved: unknown command '%s'\n", cmd);
    return 1;
}
