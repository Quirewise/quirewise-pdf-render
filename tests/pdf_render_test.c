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
                  list->ops[i].kind <= QW_PDF_RENDER_OP_SET_LINE_WIDTH,
              "op kind is known to v1");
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

int main(void) {
    test_fill_rect();
    test_bezier();
    test_clip();
    test_errors();
    if (failures != 0) {
        fprintf(stderr, "pdf_render_test: %d failure(s)\n", failures);
        return 1;
    }
    puts("pdf_render_test: all checks passed");
    return 0;
}
