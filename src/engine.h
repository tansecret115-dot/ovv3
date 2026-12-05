/*
 * OVV3 engine - minimal video engine seed
 *
 * A small clean-room engine that can evaluate a timeline with keyframed
 * parameters, run a chain of image effects, and write the result as PPM
 * frames or an uncompressed AVI file.
 *
 * This is NOT a reproduction of the VEGAS engine. The effects here are
 * original OVV3 implementations with OVV3-defined parameters; the exact
 * behaviour of the original effects has not been reverse-engineered.
 */
#ifndef OVV3_ENGINE_H
#define OVV3_ENGINE_H

#include <stddef.h>

/* ------------------------------------------------------------------ */
/* images                                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    int w, h, ch;              /* ch is currently always 3 (RGB24) */
    unsigned char *data;
} ovv3_image;

int  ovv3_image_alloc(ovv3_image *img, int w, int h);
void ovv3_image_free(ovv3_image *img);
void ovv3_image_fill(ovv3_image *img, int r, int g, int b);
int  ovv3_image_load_ppm(ovv3_image *img, const char *path);
int  ovv3_image_save_ppm(const ovv3_image *img, const char *path);
void ovv3_image_blit(ovv3_image *dst, const ovv3_image *src, int x, int y);
void ovv3_image_blit_scaled(ovv3_image *dst, const ovv3_image *src);

/* ------------------------------------------------------------------ */
/* keyframes                                                          */
/* ------------------------------------------------------------------ */

#define OVV3_KF_MAX 32

enum {
    OVV3_INTERP_HOLD = 0,
    OVV3_INTERP_LINEAR = 1,
    OVV3_INTERP_SMOOTH = 2
};

typedef struct {
    double t;
    double v;
    int interp;
} ovv3_key;

typedef struct {
    double def;                /* value when no keyframes are present */
    ovv3_key k[OVV3_KF_MAX];
    int n;
} ovv3_param;

void   ovv3_param_init(ovv3_param *p, double def);
int    ovv3_param_add(ovv3_param *p, double t, double v, int interp);
double ovv3_param_eval(const ovv3_param *p, double t);

/* ------------------------------------------------------------------ */
/* effects                                                            */
/* ------------------------------------------------------------------ */

#define OVV3_EFFECT_MAX_PARAMS 8

typedef struct {
    const char *name;
    const char *params[OVV3_EFFECT_MAX_PARAMS];   /* names, NULL-terminated */
    void (*apply)(ovv3_image *img, const ovv3_param *p, int nparams, double t);
} ovv3_effect_desc;

const ovv3_effect_desc *ovv3_effect_find(const char *name);
void ovv3_effect_list(void);

/* ------------------------------------------------------------------ */
/* timeline and render                                                */
/* ------------------------------------------------------------------ */

#define OVV3_LAYER_MAX 64
#define OVV3_LAYER_EFFECTS_MAX 16

typedef struct {
    ovv3_image img;
    int is_color;
    int r, g, b;
    double start, end;
    const ovv3_effect_desc *effects[OVV3_LAYER_EFFECTS_MAX];
    ovv3_param params[OVV3_LAYER_EFFECTS_MAX][OVV3_EFFECT_MAX_PARAMS];
    int nparams[OVV3_LAYER_EFFECTS_MAX];
    int neffects;
} ovv3_layer;

typedef struct {
    int width, height, fps;
    double duration;
    ovv3_layer layers[OVV3_LAYER_MAX];
    int nlayers;
} ovv3_project;

int ovv3_project_load(ovv3_project *pr, const char *path);
void ovv3_project_free(ovv3_project *pr);

/* Render to a directory of PPM frames ("out/frame_0001.ppm") or to an
 * uncompressed AVI. Exactly one of out_dir / out_avi may be non-NULL. */
int ovv3_render(const ovv3_project *pr, const char *out_dir, const char *out_avi);

/* ------------------------------------------------------------------ */
/* uncompressed AVI writer                                            */
/* ------------------------------------------------------------------ */

typedef struct ovv3_avi ovv3_avi;

ovv3_avi *ovv3_avi_open(const char *path, int w, int h, int fps);
int       ovv3_avi_write(ovv3_avi *a, const ovv3_image *img);
int       ovv3_avi_close(ovv3_avi *a);

#endif /* OVV3_ENGINE_H */
