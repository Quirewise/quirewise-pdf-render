#ifndef QUIREWISE_PDF_RENDER_PDF_RENDER_H
#define QUIREWISE_PDF_RENDER_PDF_RENDER_H

/*
 * Quirewise::PdfRender - PDF content stream to display list (M1, v1 subset).
 *
 * The display list is a versioned, append-only op format. Consumers switch on
 * `kind` and skip a record they do not know via `size`; kinds are never reused
 * and never renumbered.
 *
 * Version 1 covers the path and graphics-state subset: q/Q, cm, w, RG/rg/G/g/
 * K/k, m/l/c/h/re, the fill/stroke/fill-stroke variants, W/W* and n.
 * patterns, functions and annotations are planned additions; their op kinds
 * will be appended (their numbers are deliberately left free).
 *
 * Coordinates are in default user space and every path/geometry op records the
 * CTM that was in effect when the operator was issued.
 */

#include "quirewise/pdf_view/pdf_view.h"
#include "quirewise/types/status.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bumped only for ABI-incompatible changes to the declarations below. */
#define QUIREWISE_PDF_RENDER_ABI_VERSION 22u

/* Display list version; consumers reject versions they do not know. */
#define QW_PDF_DISPLAY_LIST_VERSION 20u

typedef struct QwPdfRenderMatrix {
    double a;
    double b;
    double c;
    double d;
    double e;
    double f;
} QwPdfRenderMatrix;

typedef enum QwPdfRenderOpKind {
    QW_PDF_RENDER_OP_MOVE_TO = 1,
    QW_PDF_RENDER_OP_LINE_TO = 2,
    QW_PDF_RENDER_OP_CURVE_TO = 3, /* cubic: two control points + end point */
    QW_PDF_RENDER_OP_CLOSE_PATH = 4,
    QW_PDF_RENDER_OP_RECT = 5,
    QW_PDF_RENDER_OP_FILL = 6,
    QW_PDF_RENDER_OP_STROKE = 7,
    QW_PDF_RENDER_OP_CLIP = 8,
    QW_PDF_RENDER_OP_END_PATH = 9, /* n: discard the path without painting */
    QW_PDF_RENDER_OP_SAVE = 10,
    QW_PDF_RENDER_OP_RESTORE = 11,
    QW_PDF_RENDER_OP_SET_TRANSFORM = 12,
    QW_PDF_RENDER_OP_SET_FILL_COLOR = 13,
    QW_PDF_RENDER_OP_SET_STROKE_COLOR = 14,
    QW_PDF_RENDER_OP_SET_LINE_WIDTH = 15,
    QW_PDF_RENDER_OP_TEXT = 20,
    QW_PDF_RENDER_OP_IMAGE = 21,
    QW_PDF_RENDER_OP_SHADING_AXIAL = 30,
    QW_PDF_RENDER_OP_SHADING_RADIAL = 31,
    QW_PDF_RENDER_OP_MESH_GOURAUD = 40,
    QW_PDF_RENDER_OP_SET_FILL_ALPHA = 50,
    QW_PDF_RENDER_OP_SET_STROKE_ALPHA = 51,
    QW_PDF_RENDER_OP_SET_BLEND_MODE = 52,
    QW_PDF_RENDER_OP_GROUP_BEGIN = 62,
    QW_PDF_RENDER_OP_GROUP_END = 63,
    QW_PDF_RENDER_OP_SOFT_MASK_BEGIN = 60,
    QW_PDF_RENDER_OP_SOFT_MASK_END = 61
} QwPdfRenderOpKind;

/* Embedded font program referenced by text entries. */
typedef struct QwPdfRenderFontEntry {
    uint8_t *data;          /* malloc-owned */
    size_t size;
    int is_cff;
    uint16_t units_per_em;
    char name[64];          /* resource name used for de-duplication */
    const void *scope;      /* owning view scope */
} QwPdfRenderFontEntry;

/* Resolved glyph: id and advance in 1000/em units. */
typedef struct QwPdfRenderGlyph {
    uint32_t gid;
    uint16_t advance;
} QwPdfRenderGlyph;

/* One text string in the display list's string blob. */
typedef struct QwPdfRenderTextEntry {
    uint32_t offset;        /* byte offset into QwPdfDisplayList.strings */
    uint32_t length;        /* UTF-8 byte length, no terminator required */
    uint32_t font_offset;   /* offset of the font name (0 when absent) */
    uint32_t font_length;   /* 0 when absent */
    uint32_t raw_offset;    /* original string bytes (code space), 0 = absent */
    uint32_t raw_length;
    uint8_t mode;           /* text rendering mode (Tr) */
    uint32_t stroke_color;
    double stroke_width;
    uint32_t font_index;    /* QwPdfDisplayList.fonts, UINT32_MAX = absent */
    uint32_t glyph_offset;  /* QwPdfDisplayList.glyphs */
    uint32_t glyph_count;
} QwPdfRenderTextEntry;

/* One image payload referenced by an IMAGE op. */
typedef struct QwPdfRenderImageEntry {
    const uint8_t *data;    /* malloc-owned */
    size_t size;
    const char *media_type; /* malloc-owned, e.g. "image/png" */
    uint32_t width;
    uint32_t height;
    int bits_per_component; /* raw samples: 1/2/4/8/16 */
    int color_components;   /* raw samples: 1/3/4 */
    /* /SMask: one byte per pixel, malloc-owned (may be NULL). */
    const uint8_t *mask;
    size_t mask_size;
    uint32_t mask_width;
    uint32_t mask_height;
    int has_decode;         /* /Decode mapping (2 or 6 values) */
    double decode[6];
    int flip_x;             /* the placement CTM mirrors x */
    int flip_y;
} QwPdfRenderImageEntry;

/* One tiling pattern recorded by an scn/SCN selection. The tile content was
 * interpreted once in pattern space into ops [first_op, first_op + op_count);
 * a consumer repeats that range at (i*XStep, j*YStep) offsets, transformed by
 * `matrix` and then the fill op's CTM, clipped to the filled path. */
typedef struct QwPdfRenderPattern {
    double bbox[4];
    double xstep;
    double ystep;
    QwPdfRenderMatrix matrix;
    int has_matrix;
    int paint_type;         /* 1 = coloured, 2 = uncoloured (v1: 1 only) */
    uint32_t first_op;      /* index into QwPdfDisplayList.ops */
    uint32_t op_count;
} QwPdfRenderPattern;

/* Ramp stops for shading ops. `t` is the parameter in [0,1]; duplicate t values
 * encode a hard colour transition. A 2-stop ramp with exponent != 1 keeps the
 * exponential interpolation of a type 2 function. */
typedef struct QwPdfRenderStop {
    double t;
    double r;
    double g;
    double b;
} QwPdfRenderStop;

typedef struct QwPdfRenderRamp {
    uint32_t first_stop;    /* index into QwPdfDisplayList.stops */
    uint32_t stop_count;
} QwPdfRenderRamp;

/* Gouraud mesh tables. A MESH_GOURAUD op references a vertex range and a
 * triangle range; triangles index vertices and each vertex carries its RGB. */
typedef struct QwPdfRenderMeshVertex {
    double x;
    double y;
    double r;
    double g;
    double b;
} QwPdfRenderMeshVertex;

typedef struct QwPdfRenderMeshTriangle {
    uint32_t v0;
    uint32_t v1;
    uint32_t v2;
} QwPdfRenderMeshTriangle;

/* Blend modes recorded from ExtGState /BM. */
typedef enum QwPdfBlendMode {
    QW_PDF_BLEND_NORMAL = 0,
    QW_PDF_BLEND_MULTIPLY = 1,
    QW_PDF_BLEND_SCREEN = 2,
    QW_PDF_BLEND_OVERLAY = 3,
    QW_PDF_BLEND_DARKEN = 4,
    QW_PDF_BLEND_LIGHTEN = 5,
    QW_PDF_BLEND_COLOR_DODGE = 6,
    QW_PDF_BLEND_COLOR_BURN = 7,
    QW_PDF_BLEND_HARD_LIGHT = 8,
    QW_PDF_BLEND_SOFT_LIGHT = 9,
    QW_PDF_BLEND_DIFFERENCE = 10,
    QW_PDF_BLEND_EXCLUSION = 11,
    QW_PDF_BLEND_HUE = 12,
    QW_PDF_BLEND_SATURATION = 13,
    QW_PDF_BLEND_COLOR = 14,
    QW_PDF_BLEND_LUMINOSITY = 15,
    QW_PDF_BLEND_UNKNOWN = 16
} QwPdfBlendMode;

/* Fill/clip rule used by QW_PDF_RENDER_OP_FILL and QW_PDF_RENDER_OP_CLIP. */
#define QW_PDF_FILL_RULE_NONZERO 0
#define QW_PDF_FILL_RULE_EVEN_ODD 1

typedef struct QwPdfRenderOp {
    uint32_t kind;              /* QwPdfRenderOpKind */
    uint32_t size;              /* sizeof(QwPdfRenderOp) in version 1 */
    QwPdfRenderMatrix ctm;      /* transform in effect for this operator */
    union {
        struct {
            double x;
            double y;
        } point;                /* MOVE_TO / LINE_TO */
        struct {
            double x1;
            double y1;
            double x2;
            double y2;
            double x3;
            double y3;
        } curve;                /* CURVE_TO */
        struct {
            double x;
            double y;
            double width;
            double height;
        } rect;                 /* RECT */
        struct {
            int rule;           /* FILL / CLIP */
            int pattern_index;  /* -1 = solid; else QwPdfDisplayList.patterns */
        } paint;
        struct {
            double r;
            double g;
            double b;
        } color;                /* SET_FILL_COLOR / SET_STROKE_COLOR, 0..1 */
        struct {
            double width;
        } line;                 /* SET_LINE_WIDTH in user space */
        struct {
            QwPdfRenderMatrix matrix; /* SET_TRANSFORM: the resulting CTM */
        } transform;
        struct {
            double x;           /* baseline origin in text space (matrix e/f) */
            double y;
            double size;        /* font size in points */
            uint32_t color;     /* 0xAARRGGBB, 0 = default black */
            uint32_t text_index; /* QwPdfDisplayList.texts entry */
            QwPdfRenderMatrix matrix; /* text matrix Tm at show time */
        } text;
        struct {
            double x;           /* unit-square placement in user space */
            double y;
            double width;
            double height;
            uint32_t image_index; /* QwPdfDisplayList.images entry */
        } image;
        struct {
            double x0;          /* axial endpoints in shading space */
            double y0;
            double x1;
            double y1;
            double r0;          /* start colour, 0..1 */
            double g0;
            double b0;
            double r1;          /* end colour, 0..1 */
            double g1;
            double b1;
            double exponent;    /* function /N (2-stop ramps only) */
            int extend0;
            int extend1;
            uint32_t ramp_index; /* QwPdfDisplayList.ramps entry */
        } shading;
        struct {
            double x0;          /* radial circles in shading space */
            double y0;
            double radius0;
            double x1;
            double y1;
            double radius1;
            double r0;          /* start colour, 0..1 */
            double g0;
            double b0;
            double r1;          /* end colour, 0..1 */
            double g1;
            double b1;
            double exponent;    /* function /N (2-stop ramps only) */
            int extend0;
            int extend1;
            uint32_t ramp_index; /* QwPdfDisplayList.ramps entry */
        } shading_radial;
        struct {
            uint32_t first_vertex;
            uint32_t vertex_count;
            uint32_t first_triangle;
            uint32_t triangle_count;
        } mesh;
        struct {
            double alpha;       /* 0..1 constant alpha (ca / CA) */
        } alpha;
        struct {
            int mode;           /* QwPdfBlendMode */
        } blend;
        struct {
            int luminosity;     /* 1 = /Luminosity, 0 = /Alpha */
        } soft_mask;
        struct {
            int isolated;       /* /I: group starts transparent */
            int knockout;       /* /K */
        } group;
    } data;
} QwPdfRenderOp;

typedef struct QwPdfDisplayList {
    size_t struct_size;         /* sizeof(QwPdfDisplayList) */
    uint32_t version;           /* QW_PDF_DISPLAY_LIST_VERSION */
    uint32_t flags;             /* reserved, 0 */
    size_t page_index;
    QwPdfRenderOp *ops;         /* malloc-owned, released by free */
    size_t op_count;
    char *strings;              /* malloc-owned string blob */
    size_t strings_size;
    QwPdfRenderTextEntry *texts;   /* malloc-owned */
    size_t text_count;
    QwPdfRenderFontEntry *fonts;   /* malloc-owned font programs */
    size_t font_count;
    QwPdfRenderGlyph *glyphs;      /* malloc-owned resolved glyphs */
    size_t glyph_count;
    QwPdfRenderImageEntry *images; /* malloc-owned */
    size_t image_count;
    QwPdfRenderPattern *patterns;  /* malloc-owned */
    size_t pattern_count;
    QwPdfRenderStop *stops;        /* malloc-owned ramp stops */
    size_t stop_count;
    QwPdfRenderRamp *ramps;        /* malloc-owned */
    size_t ramp_count;
    QwPdfRenderMeshVertex *mesh_vertices; /* malloc-owned */
    size_t mesh_vertex_count;
    QwPdfRenderMeshTriangle *mesh_triangles; /* malloc-owned */
    size_t mesh_triangle_count;
} QwPdfDisplayList;

/*
 * Interprets page `index` into a display list. Returns QW_STATUS_OK on
 * success; QW_STATUS_ERR_SECURITY while the document is locked;
 * QW_STATUS_ERR_RESOURCE_LIMIT when an op budget or the q/Q depth is exceeded.
 */
QW_API QwStatus qw_pdf_render_page(QwPdfViewDoc *doc, size_t index,
                                   QwPdfDisplayList *out_list);

/* Releases a display list. Resets the struct; NULL is accepted. */
QW_API void qw_pdf_display_list_free(QwPdfDisplayList *list);

/* ABI version of the linked library. */
QW_API uint32_t qw_pdf_render_abi_version(void);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_RENDER_PDF_RENDER_H */
