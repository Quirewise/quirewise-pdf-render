/* pdfrenderdump: canonical display-list digest for golden regression. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf_render/pdf_render.h"

static uint64_t qw_fnv1a(const uint8_t *data, size_t size) {
    uint64_t hash = 1469598103934665603ull;
    size_t i;
    for (i = 0u; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

static void print_ctm(const QwPdfRenderMatrix *matrix) {
    printf("ctm=%.6g,%.6g,%.6g,%.6g,%.6g,%.6g", matrix->a, matrix->b,
           matrix->c, matrix->d, matrix->e, matrix->f);
}

static void print_string(const char *text) {
    const unsigned char *cursor = (const unsigned char *)text;
    putchar('"');
    if (text != NULL) {
        while (*cursor != 0u) {
            unsigned char c = *cursor++;
            if (c == '"' || c == '\\') {
                putchar('\\');
                putchar(c);
            } else if (c == '\n') {
                fputs("\\n", stdout);
            } else if (c < 0x20u) {
                printf("\\x%02x", c);
            } else {
                putchar(c);
            }
        }
    }
    putchar('"');
}

static const char *kind_name(uint32_t kind) {
    switch (kind) {
    case QW_PDF_RENDER_OP_MOVE_TO: return "MOVE_TO";
    case QW_PDF_RENDER_OP_LINE_TO: return "LINE_TO";
    case QW_PDF_RENDER_OP_CURVE_TO: return "CURVE_TO";
    case QW_PDF_RENDER_OP_CLOSE_PATH: return "CLOSE_PATH";
    case QW_PDF_RENDER_OP_RECT: return "RECT";
    case QW_PDF_RENDER_OP_FILL: return "FILL";
    case QW_PDF_RENDER_OP_STROKE: return "STROKE";
    case QW_PDF_RENDER_OP_CLIP: return "CLIP";
    case QW_PDF_RENDER_OP_GROUP_BEGIN: return "GROUP_BEGIN";
    case QW_PDF_RENDER_OP_GROUP_END: return "GROUP_END";
    case QW_PDF_RENDER_OP_END_PATH: return "END_PATH";
    case QW_PDF_RENDER_OP_SAVE: return "SAVE";
    case QW_PDF_RENDER_OP_RESTORE: return "RESTORE";
    case QW_PDF_RENDER_OP_SET_TRANSFORM: return "SET_TRANSFORM";
    case QW_PDF_RENDER_OP_SET_FILL_COLOR: return "SET_FILL_COLOR";
    case QW_PDF_RENDER_OP_SET_STROKE_COLOR: return "SET_STROKE_COLOR";
    case QW_PDF_RENDER_OP_SET_LINE_WIDTH: return "SET_LINE_WIDTH";
    case QW_PDF_RENDER_OP_TEXT: return "TEXT";
    case QW_PDF_RENDER_OP_IMAGE: return "IMAGE";
    case QW_PDF_RENDER_OP_SHADING_AXIAL: return "SHADING_AXIAL";
    case QW_PDF_RENDER_OP_SHADING_RADIAL: return "SHADING_RADIAL";
    case QW_PDF_RENDER_OP_MESH_GOURAUD: return "MESH_GOURAUD";
    case QW_PDF_RENDER_OP_SET_FILL_ALPHA: return "SET_FILL_ALPHA";
    case QW_PDF_RENDER_OP_SET_STROKE_ALPHA: return "SET_STROKE_ALPHA";
    case QW_PDF_RENDER_OP_SET_BLEND_MODE: return "SET_BLEND_MODE";
    case QW_PDF_RENDER_OP_SOFT_MASK_BEGIN: return "SOFT_MASK_BEGIN";
    case QW_PDF_RENDER_OP_SOFT_MASK_END: return "SOFT_MASK_END";
    default: return "UNKNOWN";
    }
}

static void print_op(const QwPdfDisplayList *list, const QwPdfRenderOp *op) {
    printf("op %s ", kind_name(op->kind));
    print_ctm(&op->ctm);
    switch (op->kind) {
    case QW_PDF_RENDER_OP_MOVE_TO:
    case QW_PDF_RENDER_OP_LINE_TO:
        printf(" point=%.6g,%.6g", op->data.point.x, op->data.point.y);
        break;
    case QW_PDF_RENDER_OP_CURVE_TO:
        printf(" curve=%.6g,%.6g,%.6g,%.6g,%.6g,%.6g", op->data.curve.x1,
               op->data.curve.y1, op->data.curve.x2, op->data.curve.y2,
               op->data.curve.x3, op->data.curve.y3);
        break;
    case QW_PDF_RENDER_OP_RECT:
        printf(" rect=%.6g,%.6g,%.6g,%.6g", op->data.rect.x, op->data.rect.y,
               op->data.rect.width, op->data.rect.height);
        break;
    case QW_PDF_RENDER_OP_FILL:
    case QW_PDF_RENDER_OP_CLIP:
        printf(" rule=%d pattern=%d", op->data.paint.rule,
               op->data.paint.pattern_index);
        break;
    case QW_PDF_RENDER_OP_SET_FILL_COLOR:
    case QW_PDF_RENDER_OP_SET_STROKE_COLOR:
        printf(" color=%.6g,%.6g,%.6g", op->data.color.r, op->data.color.g,
               op->data.color.b);
        break;
    case QW_PDF_RENDER_OP_SET_LINE_WIDTH:
        printf(" width=%.6g", op->data.line.width);
        break;
    case QW_PDF_RENDER_OP_SET_TRANSFORM:
        printf(" matrix=%.6g,%.6g,%.6g,%.6g,%.6g,%.6g",
               op->data.transform.matrix.a, op->data.transform.matrix.b,
               op->data.transform.matrix.c, op->data.transform.matrix.d,
               op->data.transform.matrix.e, op->data.transform.matrix.f);
        break;
    case QW_PDF_RENDER_OP_TEXT: {
        const QwPdfRenderTextEntry *entry =
            &list->texts[op->data.text.text_index];
        printf(" matrix=%.6g,%.6g,%.6g,%.6g,%.6g,%.6g x=%.6g y=%.6g size=%.6g "
               "color=%08x tr=%u stroke=%08x/%.3g font=%u glyphs=%u text=",
               op->data.text.matrix.a, op->data.text.matrix.b,
               op->data.text.matrix.c, op->data.text.matrix.d,
               op->data.text.matrix.e, op->data.text.matrix.f,
               op->data.text.x, op->data.text.y, op->data.text.size,
               op->data.text.color, entry->mode, entry->stroke_color,
               entry->stroke_width, entry->font_index, entry->glyph_count);
        if (entry->offset + entry->length <= list->strings_size) {
            char text[512];
            size_t length = entry->length;
            if (length >= sizeof(text)) length = sizeof(text) - 1u;
            memcpy(text, list->strings + entry->offset, length);
            text[length] = '\0';
            print_string(text);
        } else {
            print_string("");
        }
        printf(" font=");
        if (entry->font_length > 0u &&
            entry->font_offset + entry->font_length <= list->strings_size) {
            char font[128];
            size_t length = entry->font_length;
            if (length >= sizeof(font)) length = sizeof(font) - 1u;
            memcpy(font, list->strings + entry->font_offset, length);
            font[length] = '\0';
            print_string(font);
        } else {
            print_string("");
        }
        break;
    }
    case QW_PDF_RENDER_OP_SHADING_AXIAL:
        printf(" coords=%.6g,%.6g,%.6g,%.6g colors=%.6g,%.6g,%.6g->%.6g,%.6g,%.6g "
               "exponent=%.6g extend=%d,%d ramp=%u",
               op->data.shading.x0, op->data.shading.y0, op->data.shading.x1,
               op->data.shading.y1, op->data.shading.r0, op->data.shading.g0,
               op->data.shading.b0, op->data.shading.r1, op->data.shading.g1,
               op->data.shading.b1, op->data.shading.exponent,
               op->data.shading.extend0, op->data.shading.extend1,
               op->data.shading.ramp_index);
        break;
    case QW_PDF_RENDER_OP_SHADING_RADIAL:
        printf(" circles=%.6g,%.6g,%.6g,%.6g,%.6g,%.6g "
               "colors=%.6g,%.6g,%.6g->%.6g,%.6g,%.6g exponent=%.6g extend=%d,%d "
               "ramp=%u",
               op->data.shading_radial.x0, op->data.shading_radial.y0,
               op->data.shading_radial.radius0, op->data.shading_radial.x1,
               op->data.shading_radial.y1,
               op->data.shading_radial.radius1,
               op->data.shading_radial.r0, op->data.shading_radial.g0,
               op->data.shading_radial.b0, op->data.shading_radial.r1,
               op->data.shading_radial.g1, op->data.shading_radial.b1,
               op->data.shading_radial.exponent,
               op->data.shading_radial.extend0,
               op->data.shading_radial.extend1,
               op->data.shading_radial.ramp_index);
        break;
    case QW_PDF_RENDER_OP_MESH_GOURAUD:
        printf(" vertices=%u+%u triangles=%u+%u", op->data.mesh.first_vertex,
               op->data.mesh.vertex_count, op->data.mesh.first_triangle,
               op->data.mesh.triangle_count);
        break;
    case QW_PDF_RENDER_OP_SET_FILL_ALPHA:
    case QW_PDF_RENDER_OP_SET_STROKE_ALPHA:
        printf(" alpha=%.6g", op->data.alpha.alpha);
        break;
    case QW_PDF_RENDER_OP_SET_BLEND_MODE:
        printf(" mode=%d", op->data.blend.mode);
        break;
    case QW_PDF_RENDER_OP_GROUP_BEGIN:
        printf(" isolated=%d knockout=%d", op->data.group.isolated,
               op->data.group.knockout);
        break;
    case QW_PDF_RENDER_OP_GROUP_END:
        break;
    case QW_PDF_RENDER_OP_SOFT_MASK_BEGIN:
        printf(" luminosity=%d", op->data.soft_mask.luminosity);
        break;
    case QW_PDF_RENDER_OP_IMAGE: {
        const QwPdfRenderImageEntry *entry =
            &list->images[op->data.image.image_index];
        uint64_t hash = entry->data != NULL
                            ? qw_fnv1a(entry->data, entry->size)
                            : 0ull;
        printf(" rect=%.6g,%.6g,%.6g,%.6g media=%s size=%zu decode=%d[%g,%g,%g] flip=%d,%d width=%u height=%u "
               "hash=%016llx",
               op->data.image.x, op->data.image.y, op->data.image.width,
               op->data.image.height,
               entry->media_type != NULL ? entry->media_type : "null",
               entry->size, entry->has_decode, entry->decode[0], entry->decode[1], entry->decode[2], entry->flip_x, entry->flip_y,
               entry->width, entry->height,
               (unsigned long long)hash);
        break;
    }
    default:
        break;
    }
    putchar('\n');
}

int main(int argc, char **argv) {
    const char *path = NULL;
    long page = 0;
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    QwError error;
    QwStatus status;
    size_t i;

    for (i = 1u; i < (size_t)argc; ++i) {
        if (strcmp(argv[i], "--page") == 0 && i + 1u < (size_t)argc) {
            page = strtol(argv[++i], NULL, 10);
        } else if (path == NULL) {
            path = argv[i];
        }
    }
    if (path == NULL) {
        fprintf(stderr, "usage: %s [--page N] FILE.pdf\n", argv[0]);
        return 2;
    }
    qw_error_clear(&error);
    status = qw_pdf_view_open_file(path, NULL, &doc, &error);
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "open failed: %s (%s)\n", error.message,
                error.code);
        return 1;
    }
    memset(&list, 0, sizeof(list));
    status = qw_pdf_render_page(doc, (size_t)page, &list);
    if (status != QW_STATUS_OK) {
        fprintf(stderr, "render failed: %s\n", qw_status_name(status));
        qw_pdf_view_close(doc);
        return 1;
    }
    printf("display-list version=%u page=%ld ops=%zu\n", list.version,
           page, list.op_count);
    for (i = 0u; i < list.op_count; ++i) {
        print_op(&list, &list.ops[i]);
    }
    for (i = 0u; i < list.ramp_count; ++i) {
        const QwPdfRenderRamp *ramp = &list.ramps[i];
        size_t stop;
        printf("ramp %zu stops=%u", i, ramp->stop_count);
        for (stop = 0u; stop < ramp->stop_count; ++stop) {
            const QwPdfRenderStop *s = &list.stops[ramp->first_stop + stop];
            printf(" %.6g:%.6g,%.6g,%.6g", s->t, s->r, s->g, s->b);
        }
        putchar('\n');
    }
    for (i = 0u; i < list.pattern_count; ++i) {
        const QwPdfRenderPattern *pattern = &list.patterns[i];
        printf("pattern %zu bbox=%.6g,%.6g,%.6g,%.6g xstep=%.6g ystep=%.6g "
               "paint=%d ops=%u+%u\n",
               i, pattern->bbox[0], pattern->bbox[1], pattern->bbox[2],
               pattern->bbox[3], pattern->xstep, pattern->ystep,
               pattern->paint_type, pattern->first_op, pattern->op_count);
    }
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
    return 0;
}
