#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf_render/pdf_render.h"

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        ++failures;
        fprintf(stderr, "pdf_render_test: %s\n", message);
    }
}

static const char *data_dir(void) {
    const char *dir = getenv("QW_PDF_RENDER_DATA_DIR");
    return dir != NULL ? dir : ".";
}

static int open_fixture(QwPdfViewDoc **out_doc, const char *name) {
    char path[1024];
    QwPdfViewDoc *doc = NULL;

    snprintf(path, sizeof(path), "%s/%s", data_dir(), name);
    if (qw_pdf_view_open_file(path, NULL, &doc, NULL) != QW_STATUS_OK) {
        return 0;
    }
    *out_doc = doc;
    return 1;
}

static int has_kind(const QwPdfDisplayList *list, uint32_t kind) {
    size_t i;
    for (i = 0u; i < list->op_count; ++i) {
        if (list->ops[i].kind == kind) {
            return 1;
        }
    }
    return 0;
}

static size_t count_kind(const QwPdfDisplayList *list, uint32_t kind) {
    size_t i;
    size_t count = 0u;
    for (i = 0u; i < list->op_count; ++i) {
        if (list->ops[i].kind == kind) {
            ++count;
        }
    }
    return count;
}

static void check_records(const QwPdfDisplayList *list) {
    size_t i;
    check(list->version == QW_PDF_DISPLAY_LIST_VERSION, "list version");
    check(list->struct_size == sizeof(QwPdfDisplayList), "list struct size");
    for (i = 0u; i < list->op_count; ++i) {
        check(list->ops[i].size == sizeof(QwPdfRenderOp),
              "op record size is stable");
        check(list->ops[i].kind >= QW_PDF_RENDER_OP_MOVE_TO &&
                  (list->ops[i].kind <= QW_PDF_RENDER_OP_SET_LINE_WIDTH ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_TEXT ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_IMAGE ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_SHADING_AXIAL ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_SHADING_RADIAL ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_MESH_GOURAUD ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_SET_FILL_ALPHA ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_SET_STROKE_ALPHA ||
                   list->ops[i].kind == QW_PDF_RENDER_OP_SET_BLEND_MODE),
              "op kind is known to the current ABI");
    }
}

static void test_fill_rect(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;

    check(open_fixture(&doc, "fill-rect.pdf"), "fill-rect opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "fill-rect renders");
    check(list.op_count > 0u, "fill-rect has ops");
    check(list.page_index == 0u, "page index recorded");
    check(has_kind(&list, QW_PDF_RENDER_OP_RECT), "fill-rect emits RECT");
    check(has_kind(&list, QW_PDF_RENDER_OP_FILL), "fill-rect emits FILL");
    check(count_kind(&list, QW_PDF_RENDER_OP_FILL) >= 1u, "fill count");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    check(list.ops == NULL && list.op_count == 0u, "free clears the list");
    qw_pdf_display_list_free(NULL);
    qw_pdf_view_close(doc);
}

static void test_bezier(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;

    check(open_fixture(&doc, "bezier-circle.pdf"), "bezier opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK, "bezier renders");
    check(count_kind(&list, QW_PDF_RENDER_OP_CURVE_TO) >= 1u,
          "bezier emits CURVE_TO");
    check(has_kind(&list, QW_PDF_RENDER_OP_MOVE_TO), "bezier emits MOVE_TO");
    check(has_kind(&list, QW_PDF_RENDER_OP_FILL) ||
              has_kind(&list, QW_PDF_RENDER_OP_STROKE),
          "bezier paints");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}

static void test_clip(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;

    check(open_fixture(&doc, "clip-fill.pdf"), "clip fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK, "clip renders");
    check(has_kind(&list, QW_PDF_RENDER_OP_CLIP), "clip emits CLIP");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}

static void test_errors(void) {
    QwPdfViewDoc *encrypted = NULL;
    QwPdfDisplayList list;

    check(open_fixture(&encrypted, "encrypted-rc4.pdf"), "encrypted opens");
    if (encrypted != NULL) {
        memset(&list, 0, sizeof(list));
        check(qw_pdf_render_page(encrypted, 0u, &list) ==
                  QW_STATUS_ERR_SECURITY,
              "locked document refuses rendering");
        qw_pdf_view_close(encrypted);
    }
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(NULL, 0u, &list) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "null handle rejected");
    check(qw_pdf_render_abi_version() == QUIREWISE_PDF_RENDER_ABI_VERSION,
          "abi version");
}


static void test_text_ops(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;

    check(open_fixture(&doc, "cff-text.pdf"), "text fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK, "text renders");
    check(has_kind(&list, QW_PDF_RENDER_OP_TEXT), "BT/ET emits TEXT");
    check(list.text_count > 0u, "text table populated");
    if (list.text_count > 0u) {
        const QwPdfRenderTextEntry *entry = &list.texts[0];
        check(entry->offset + entry->length <= list.strings_size,
              "text string inside blob");
        check(entry->length > 0u, "text string is not empty");
        check(memcmp(list.strings + entry->offset, "AB", 2u) == 0,
              "text content is AB");
    }
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}

static void test_image_ops(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;

    check(open_fixture(&doc, "image-dct-decode.pdf"), "image fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK, "image renders");
    check(has_kind(&list, QW_PDF_RENDER_OP_IMAGE), "image emits IMAGE");
    check(list.image_count > 0u, "image table populated");
    if (list.image_count > 0u) {
        const QwPdfRenderImageEntry *entry = &list.images[0];
        check(entry->data != NULL && entry->size > 0u, "image payload");
        check(entry->media_type != NULL, "image media type");
        check(strcmp(entry->media_type, "image/jpeg") == 0,
              "encoded codec payload keeps its media type");
        check(entry->width > 0u && entry->height > 0u, "image dimensions");
    }
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_forms(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int saw_transformed_rect = 0;

    check(open_fixture(&doc, "form-rect.pdf"), "form fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "form page renders");
    check(has_kind(&list, QW_PDF_RENDER_OP_RECT), "form content emits RECT");
    check(has_kind(&list, QW_PDF_RENDER_OP_FILL), "form content emits FILL");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_RECT &&
            list.ops[i].ctm.a == 10.0 && list.ops[i].ctm.d == 10.0 &&
            list.ops[i].ctm.e == 20.0 && list.ops[i].ctm.f == 30.0) {
            saw_transformed_rect = 1;
            break;
        }
    }
    check(saw_transformed_rect, "form content carries the composed CTM");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_form_resources(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    double first_x = 0.0;
    double second_x = 0.0;
    int seen = 0;

    check(open_fixture(&doc, "form-text.pdf"), "form-text opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "form-text renders");
    check(has_kind(&list, QW_PDF_RENDER_OP_TEXT),
          "form text emits TEXT");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind != QW_PDF_RENDER_OP_TEXT) {
            continue;
        }
        if (seen == 0) {
            first_x = list.ops[i].data.text.x;
            seen = 1;
        } else if (seen == 1) {
            second_x = list.ops[i].data.text.x;
            seen = 2;
        }
    }
    check(seen == 2, "two form text runs");
    if (seen == 2) {
        check(second_x - first_x > 15.5 && second_x - first_x < 15.7,
              "advance uses the form font widths");
    }
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_annotations(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int saw_annotation_rect = 0;

    check(open_fixture(&doc, "annot-square.pdf"), "annot fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "annot page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_RECT &&
            list.ops[i].ctm.a == 5.0 && list.ops[i].ctm.d == 5.0 &&
            list.ops[i].ctm.e == 50.0 && list.ops[i].ctm.f == 50.0 &&
            list.ops[i].data.rect.width == 10.0) {
            saw_annotation_rect = 1;
            break;
        }
    }
    check(saw_annotation_rect, "appearance is placed into the annotation rect");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_shading(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "shading-axial.pdf"), "shading fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "shading page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_SHADING_AXIAL) {
            check(list.ops[i].ctm.e == 20.0 && list.ops[i].ctm.f == 30.0,
                  "shading carries the CTM");
            check(list.ops[i].data.shading.x1 == 100.0, "axial coords");
            check(list.ops[i].data.shading.r0 == 1.0 &&
                      list.ops[i].data.shading.b0 == 0.0,
                  "start colour");
            check(list.ops[i].data.shading.b1 == 1.0, "end colour");
            seen = 1;
            break;
        }
    }
    check(seen, "shading op emitted");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_radial_shading(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "shading-radial.pdf"), "radial fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "radial page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_SHADING_RADIAL) {
            check(list.ops[i].ctm.e == 10.0 && list.ops[i].ctm.f == 20.0,
                  "radial carries the CTM");
            check(list.ops[i].data.shading_radial.radius1 == 100.0,
                  "radial radius");
            check(list.ops[i].data.shading_radial.r0 == 1.0 &&
                      list.ops[i].data.shading_radial.b1 == 1.0,
                  "radial colours");
            check(list.ops[i].data.shading_radial.extend1 == 0,
                  "radial extend flags");
            seen = 1;
            break;
        }
    }
    check(seen, "radial op emitted");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_tiling_pattern(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int filled_with_pattern = 0;

    check(open_fixture(&doc, "tiling-pattern.pdf"), "pattern fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "pattern page renders");
    check(list.pattern_count == 1u, "one pattern recorded");
    if (list.pattern_count == 1u) {
        check(list.patterns[0].xstep == 10.0 &&
                  list.patterns[0].ystep == 10.0,
              "pattern steps");
        check(list.patterns[0].op_count >= 2u, "tile ops recorded");
    }
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_FILL &&
            list.ops[i].data.paint.pattern_index == 0) {
            filled_with_pattern = 1;
            break;
        }
    }
    check(filled_with_pattern, "fill references the pattern");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_stitched_shading(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "shading-stitched.pdf"), "stitched opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "stitched page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_SHADING_AXIAL) {
            uint32_t ramp = list.ops[i].data.shading.ramp_index;
            check(ramp < list.ramp_count, "ramp index valid");
            if (ramp < list.ramp_count) {
                check(list.ramps[ramp].stop_count == 3u, "three ramp stops");
                check(list.stops[list.ramps[ramp].first_stop + 1u].t == 0.5,
                      "middle stop at 0.5");
                check(list.stops[list.ramps[ramp].first_stop + 1u].g == 1.0,
                      "middle stop is green");
            }
            seen = 1;
            break;
        }
    }
    check(seen, "stitched shading op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_sampled_shading(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "shading-sampled.pdf"), "sampled opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "sampled page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_SHADING_AXIAL) {
            uint32_t ramp = list.ops[i].data.shading.ramp_index;
            check(ramp < list.ramp_count, "sampled ramp index");
            if (ramp < list.ramp_count) {
                check(list.ramps[ramp].stop_count == 4u, "four ramp stops");
            }
            seen = 1;
            break;
        }
    }
    check(seen, "sampled shading op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_uncolored_pattern(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int color_baked = 0;
    int fill_pattern = 0;

    check(open_fixture(&doc, "tiling-uncolored.pdf"), "uncolored opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "uncolored page renders");
    check(list.pattern_count == 1u, "one uncolored pattern");
    if (list.pattern_count == 1u) {
        const QwPdfRenderPattern *pattern = &list.patterns[0];
        check(pattern->paint_type == 2, "pattern paint type");
        for (i = 0u; i < pattern->op_count; ++i) {
            const QwPdfRenderOp *op = &list.ops[pattern->first_op + i];
            if (op->kind == QW_PDF_RENDER_OP_SET_FILL_COLOR &&
                op->data.color.r == 1.0 && op->data.color.g == 0.0) {
                color_baked = 1;
            }
        }
    }
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_FILL &&
            list.ops[i].data.paint.pattern_index == 0) {
            fill_pattern = 1;
        }
    }
    check(color_baked, "scn colour is baked into the tile range");
    check(fill_pattern, "page fill uses the uncolored pattern");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_inline_images(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "inline-image.pdf"), "inline opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "inline page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_IMAGE) {
            uint32_t index = list.ops[i].data.image.image_index;
            check(index < list.image_count, "inline image index");
            if (index < list.image_count) {
                check(list.images[index].size == 6u, "inline payload");
                check(list.images[index].media_type != NULL &&
                          strcmp(list.images[index].media_type,
                                 "application/octet-stream") == 0,
                      "inline media");
            }
            check(list.ops[i].ctm.a == 10.0 && list.ops[i].ctm.e == 20.0,
                  "inline CTM");
            check(list.ops[i].data.image.width == 1.0,
                  "inline unit square");
            seen = 1;
            break;
        }
    }
    check(seen, "inline image op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_mesh(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "mesh-gouraud.pdf"), "mesh opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "mesh page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_MESH_GOURAUD) {
            check(list.ops[i].data.mesh.vertex_count == 3u,
                  "mesh vertex count");
            check(list.ops[i].data.mesh.triangle_count == 1u,
                  "mesh triangle count");
            check(list.mesh_vertex_count >= 3u, "mesh vertex table");
            check(list.mesh_triangles[0].v0 == 0u &&
                      list.mesh_triangles[0].v2 == 2u,
                  "triangle indices");
            seen = 1;
            break;
        }
    }
    check(seen, "mesh op emitted");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_mesh_lattice(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "mesh-lattice.pdf"), "lattice opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "lattice page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_MESH_GOURAUD) {
            check(list.ops[i].data.mesh.triangle_count == 2u,
                  "lattice triangle count");
            check(list.ops[i].data.mesh.vertex_count == 4u,
                  "lattice vertex count");
            seen = 1;
            break;
        }
    }
    check(seen, "lattice mesh op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_mesh_coons(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "mesh-coons.pdf"), "coons opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "coons page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_MESH_GOURAUD) {
            check(list.ops[i].data.mesh.triangle_count == 72u,
                  "coons triangles");
            check(list.ops[i].data.mesh.vertex_count == 49u,
                  "coons vertices");
            seen = 1;
            break;
        }
    }
    check(seen, "coons mesh op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_mesh_tensor(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int seen = 0;

    check(open_fixture(&doc, "mesh-tensor.pdf"), "tensor opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "tensor page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_MESH_GOURAUD) {
            check(list.ops[i].data.mesh.triangle_count == 72u,
                  "tensor triangles");
            check(list.ops[i].data.mesh.vertex_count == 49u,
                  "tensor vertices");
            seen = 1;
            break;
        }
    }
    check(seen, "tensor mesh op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_alpha(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int saw_fill_alpha = 0;
    int saw_blend = 0;

    check(open_fixture(&doc, "alpha-fill.pdf"), "alpha fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "alpha page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_SET_FILL_ALPHA &&
            list.ops[i].data.alpha.alpha == 0.5) {
            saw_fill_alpha = 1;
        }
        if (list.ops[i].kind == QW_PDF_RENDER_OP_SET_BLEND_MODE &&
            list.ops[i].data.blend.mode == QW_PDF_BLEND_MULTIPLY) {
            saw_blend = 1;
        }
    }
    check(saw_fill_alpha, "fill alpha op");
    check(saw_blend, "blend mode op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}


static void test_blend_mode(void) {
    QwPdfViewDoc *doc = NULL;
    QwPdfDisplayList list;
    size_t i;
    int saw_multiply = 0;

    check(open_fixture(&doc, "blend-multiply.pdf"), "blend fixture opens");
    if (doc == NULL) return;
    memset(&list, 0, sizeof(list));
    check(qw_pdf_render_page(doc, 0u, &list) == QW_STATUS_OK,
          "blend page renders");
    for (i = 0u; i < list.op_count; ++i) {
        if (list.ops[i].kind == QW_PDF_RENDER_OP_SET_BLEND_MODE &&
            list.ops[i].data.blend.mode == QW_PDF_BLEND_MULTIPLY) {
            saw_multiply = 1;
        }
    }
    check(saw_multiply, "multiply blend op");
    check_records(&list);
    qw_pdf_display_list_free(&list);
    qw_pdf_view_close(doc);
}

int main(void) {
    test_fill_rect();
    test_bezier();
    test_clip();
    test_text_ops();
    test_image_ops();
    test_forms();
    test_form_resources();
    test_annotations();
    test_shading();
    test_radial_shading();
    test_tiling_pattern();
    test_stitched_shading();
    test_sampled_shading();
    test_uncolored_pattern();
    test_inline_images();
    test_mesh();
    test_mesh_lattice();
    test_mesh_coons();
    test_mesh_tensor();
    test_alpha();
    test_blend_mode();
    test_errors();
    if (failures != 0) {
        fprintf(stderr, "pdf_render_test: %d failure(s)\n", failures);
        return 1;
    }
    puts("pdf_render_test: all checks passed");
    return 0;
}
