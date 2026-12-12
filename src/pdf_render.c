/*
 * Content stream interpreter (v1): paths, graphics state and colours.
 *
 * Tokenising is intentionally small and local: the parser in quirewise-pdf owns
 * the object model, this file only walks the decoded page content bytes.
 */

#include "quirewise/pdf_render/pdf_render.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define QW_PDF_MAX_OPS ((size_t)1000000u)
#define QW_PDF_MAX_OPERANDS 64u
#define QW_PDF_MAX_DEPTH 64u

typedef enum QwPdfTokKind {
    QW_PDF_TOK_EOF = 0,
    QW_PDF_TOK_NUMBER = 1,
    QW_PDF_TOK_OP = 2,
    QW_PDF_TOK_OTHER = 3,
    QW_PDF_TOK_NAME = 4,
    QW_PDF_TOK_STRING = 5
} QwPdfTokKind;

typedef struct QwPdfLexer {
    const uint8_t *data;
    size_t size;
    size_t pos;
} QwPdfLexer;

typedef struct QwPdfToken {
    QwPdfTokKind kind;
    double number;
    char text[64];
    uint8_t bytes[512];
    size_t length;
} QwPdfToken;

typedef struct QwPdfGraphicsState {
    QwPdfRenderMatrix ctm;
    double fill[3];
    double stroke[3];
    double line_width;
} QwPdfGraphicsState;

typedef struct QwPdfInterpreter {
    QwPdfGraphicsState state;
    QwPdfGraphicsState stack[QW_PDF_MAX_DEPTH];
    size_t depth;
    double operands[QW_PDF_MAX_OPERANDS];
    size_t operand_count;
    double current_x;
    double current_y;
    int path_open;
    int pending_clip;
    int pending_clip_rule;
    QwPdfRenderOp *ops;
    size_t op_count;
    size_t op_capacity;
    int stop;
    /* text state */
    char pending_name[64];
    int has_pending_name;
    uint8_t pending_string[512];
    size_t pending_length;
    struct {
        int is_number;
        double number;
        uint8_t bytes[512];
        size_t length;
    } elements[64];
    size_t element_count;
    int in_array;
    QwPdfViewDoc *doc;
    size_t page_index;
    char font_name[64];
    double font_size;
    QwPdfRenderMatrix tm;
    QwPdfRenderMatrix tlm;
    double leading;
    int text_active;
    int text_render_mode;
    int oc_hidden;
    /* display list text tables */
    char *strings;
    size_t strings_size;
    size_t strings_capacity;
    QwPdfRenderTextEntry *texts;
    size_t text_count;
    size_t text_capacity;
    /* page image table and emitted image entries */
    const QwPdfViewPageImages *page_images;
    QwPdfRenderImageEntry *images;
    size_t image_count;
    size_t image_capacity;
    QwPdfRenderFontEntry *fonts;
    size_t font_count;
    QwPdfRenderGlyph *glyphs;
    size_t glyph_count;
    uint32_t pending_font_index;
    uint32_t pending_glyph_offset;
    uint32_t pending_glyph_count;
    const QwPdfViewPageForms *forms;
    size_t form_depth;
    QwPdfViewScope *scopes[16];
    size_t scope_depth;
    QwPdfRenderPattern *patterns;
    size_t pattern_count;
    size_t pattern_capacity;
    int current_pattern;
    size_t pattern_depth;
    QwPdfRenderStop *stops;
    size_t stop_count;
    size_t stop_capacity;
    QwPdfRenderRamp *ramps;
    size_t ramp_count;
    size_t ramp_capacity;
    const QwPdfViewPageInlineImages *inlines;
    size_t inline_cursor;
    QwPdfRenderMeshVertex *mesh_vertices;
    size_t mesh_vertex_count;
    size_t mesh_vertex_capacity;
    QwPdfRenderMeshTriangle *mesh_triangles;
    size_t mesh_triangle_count;
    size_t mesh_triangle_capacity;
} QwPdfInterpreter;

static QwPdfRenderOp *qw_pdf_emit(QwPdfInterpreter *interpreter,
                                  uint32_t kind);


static int qw_pdf_emit_ramp(QwPdfInterpreter *interpreter,
                            const QwPdfViewShading *shading,
                            uint32_t *out_index) {
    QwPdfRenderRamp *ramp;
    size_t needed = shading->stop_count >= 2 ? (size_t)shading->stop_count : 2u;
    size_t i;

    if (interpreter->ramp_count == interpreter->ramp_capacity) {
        size_t next = interpreter->ramp_capacity == 0u
                          ? 4u
                          : interpreter->ramp_capacity * 2u;
        QwPdfRenderRamp *grown = (QwPdfRenderRamp *)realloc(
            interpreter->ramps, next * sizeof(QwPdfRenderRamp));
        if (grown == NULL) {
            interpreter->stop = 1;
            return 0;
        }
        interpreter->ramps = grown;
        interpreter->ramp_capacity = next;
    }
    if (interpreter->stop_count + needed > interpreter->stop_capacity) {
        size_t next = interpreter->stop_capacity == 0u
                          ? 8u
                          : interpreter->stop_capacity;
        QwPdfRenderStop *grown;
        while (next < interpreter->stop_count + needed) {
            next *= 2u;
        }
        grown = (QwPdfRenderStop *)realloc(interpreter->stops,
                                           next * sizeof(QwPdfRenderStop));
        if (grown == NULL) {
            interpreter->stop = 1;
            return 0;
        }
        interpreter->stops = grown;
        interpreter->stop_capacity = next;
    }
    ramp = &interpreter->ramps[interpreter->ramp_count];
    ramp->first_stop = (uint32_t)interpreter->stop_count;
    ramp->stop_count = (uint32_t)needed;
    if (shading->stop_count >= 2) {
        for (i = 0u; i < needed; ++i) {
            QwPdfRenderStop *stop = &interpreter->stops[interpreter->stop_count + i];
            stop->t = shading->stop_t[i];
            stop->r = shading->stop_rgb[i][0];
            stop->g = shading->stop_rgb[i][1];
            stop->b = shading->stop_rgb[i][2];
        }
    } else {
        QwPdfRenderStop *first = &interpreter->stops[interpreter->stop_count];
        QwPdfRenderStop *second = first + 1;
        first->t = 0.0;
        first->r = shading->c0[0];
        first->g = shading->c0[1];
        first->b = shading->c0[2];
        second->t = 1.0;
        second->r = shading->c1[0];
        second->g = shading->c1[1];
        second->b = shading->c1[2];
    }
    *out_index = (uint32_t)interpreter->ramp_count;
    ++interpreter->ramp_count;
    interpreter->stop_count += needed;
    return 1;
}


static int qw_pdf_ensure_mesh_capacity(QwPdfInterpreter *interpreter,
                                       size_t vertices, size_t triangles) {
    if (interpreter->mesh_vertex_count + vertices >
        interpreter->mesh_vertex_capacity) {
        size_t next = interpreter->mesh_vertex_capacity == 0u
                          ? 16u
                          : interpreter->mesh_vertex_capacity;
        QwPdfRenderMeshVertex *grown;
        while (next < interpreter->mesh_vertex_count + vertices) {
            next *= 2u;
        }
        grown = (QwPdfRenderMeshVertex *)realloc(
            interpreter->mesh_vertices, next * sizeof(QwPdfRenderMeshVertex));
        if (grown == NULL) {
            interpreter->stop = 1;
            return 0;
        }
        interpreter->mesh_vertices = grown;
        interpreter->mesh_vertex_capacity = next;
    }
    if (interpreter->mesh_triangle_count + triangles >
        interpreter->mesh_triangle_capacity) {
        size_t next = interpreter->mesh_triangle_capacity == 0u
                          ? 16u
                          : interpreter->mesh_triangle_capacity;
        QwPdfRenderMeshTriangle *grown;
        while (next < interpreter->mesh_triangle_count + triangles) {
            next *= 2u;
        }
        grown = (QwPdfRenderMeshTriangle *)realloc(
            interpreter->mesh_triangles,
            next * sizeof(QwPdfRenderMeshTriangle));
        if (grown == NULL) {
            interpreter->stop = 1;
            return 0;
        }
        interpreter->mesh_triangles = grown;
        interpreter->mesh_triangle_capacity = next;
    }
    return 1;
}

static void qw_pdf_emit_mesh(QwPdfInterpreter *interpreter, const char *name) {
    QwPdfViewMesh mesh;
    QwPdfRenderOp *op;
    size_t i;

    if (interpreter->doc == NULL || interpreter->scope_depth == 0u) {
        return;
    }
    memset(&mesh, 0, sizeof(mesh));
    if (qw_pdf_view_mesh_in_scope(
            interpreter->doc,
            interpreter->scopes[interpreter->scope_depth - 1u], name,
            &mesh) != QW_STATUS_OK) {
        return;
    }
    if (mesh.triangle_count == 0u ||
        !qw_pdf_ensure_mesh_capacity(interpreter, mesh.vertex_count,
                                     mesh.triangle_count)) {
        qw_pdf_view_mesh_free(&mesh);
        return;
    }
    op = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_MESH_GOURAUD);
    if (op == NULL) {
        qw_pdf_view_mesh_free(&mesh);
        return;
    }
    op->data.mesh.first_vertex = (uint32_t)interpreter->mesh_vertex_count;
    op->data.mesh.vertex_count = (uint32_t)mesh.vertex_count;
    op->data.mesh.first_triangle = (uint32_t)interpreter->mesh_triangle_count;
    op->data.mesh.triangle_count = (uint32_t)mesh.triangle_count;
    for (i = 0u; i < mesh.vertex_count; ++i) {
        QwPdfRenderMeshVertex *vertex =
            &interpreter->mesh_vertices[interpreter->mesh_vertex_count + i];
        vertex->x = mesh.vertices[i].x;
        vertex->y = mesh.vertices[i].y;
        vertex->r = mesh.vertices[i].rgb[0];
        vertex->g = mesh.vertices[i].rgb[1];
        vertex->b = mesh.vertices[i].rgb[2];
    }
    for (i = 0u; i < mesh.triangle_count; ++i) {
        QwPdfRenderMeshTriangle *triangle =
            &interpreter->mesh_triangles[interpreter->mesh_triangle_count + i];
        triangle->v0 = mesh.triangles[i].v0;
        triangle->v1 = mesh.triangles[i].v1;
        triangle->v2 = mesh.triangles[i].v2;
    }
    interpreter->mesh_vertex_count += mesh.vertex_count;
    interpreter->mesh_triangle_count += mesh.triangle_count;
    qw_pdf_view_mesh_free(&mesh);
}


static int qw_pdf_blend_mode_from_name(const char *name) {
    if (name == NULL) return QW_PDF_BLEND_NORMAL;
    if (strcmp(name, "Normal") == 0) return QW_PDF_BLEND_NORMAL;
    if (strcmp(name, "Multiply") == 0) return QW_PDF_BLEND_MULTIPLY;
    if (strcmp(name, "Screen") == 0) return QW_PDF_BLEND_SCREEN;
    if (strcmp(name, "Overlay") == 0) return QW_PDF_BLEND_OVERLAY;
    if (strcmp(name, "Darken") == 0) return QW_PDF_BLEND_DARKEN;
    if (strcmp(name, "Lighten") == 0) return QW_PDF_BLEND_LIGHTEN;
    if (strcmp(name, "ColorDodge") == 0) return QW_PDF_BLEND_COLOR_DODGE;
    if (strcmp(name, "ColorBurn") == 0) return QW_PDF_BLEND_COLOR_BURN;
    if (strcmp(name, "HardLight") == 0) return QW_PDF_BLEND_HARD_LIGHT;
    if (strcmp(name, "SoftLight") == 0) return QW_PDF_BLEND_SOFT_LIGHT;
    if (strcmp(name, "Difference") == 0) return QW_PDF_BLEND_DIFFERENCE;
    if (strcmp(name, "Exclusion") == 0) return QW_PDF_BLEND_EXCLUSION;
    if (strcmp(name, "Hue") == 0) return QW_PDF_BLEND_HUE;
    if (strcmp(name, "Saturation") == 0) return QW_PDF_BLEND_SATURATION;
    if (strcmp(name, "Color") == 0) return QW_PDF_BLEND_COLOR;
    if (strcmp(name, "Luminosity") == 0) return QW_PDF_BLEND_LUMINOSITY;
    return QW_PDF_BLEND_UNKNOWN;
}

static void qw_pdf_emit_pattern(QwPdfInterpreter *interpreter,
                                const char *name, const double *color,
                                size_t color_components);


static int qw_pdf_is_space(uint8_t c) {
    return c == 0u || c == 9u || c == 10u || c == 12u || c == 13u || c == 32u;
}

static int qw_pdf_is_delimiter(uint8_t c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' ||
           c == ']' || c == '{' || c == '}' || c == '/' || c == '%';
}

static void qw_pdf_lexer_skip(QwPdfLexer *lexer) {
    for (;;) {
        while (lexer->pos < lexer->size &&
               qw_pdf_is_space(lexer->data[lexer->pos])) {
            ++lexer->pos;
        }
        if (lexer->pos < lexer->size && lexer->data[lexer->pos] == '%') {
            while (lexer->pos < lexer->size && lexer->data[lexer->pos] != '\n' &&
                   lexer->data[lexer->pos] != '\r') {
                ++lexer->pos;
            }
            continue;
        }
        break;
    }
}

static int qw_pdf_hex_digit(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t qw_pdf_string_put(QwPdfToken *token, uint8_t byte) {
    if (token->length < sizeof(token->bytes)) {
        token->bytes[token->length++] = byte;
    }
    return token->length;
}

static void qw_pdf_lexer_string(QwPdfLexer *lexer, QwPdfToken *token) {
    int depth = 0;

    while (lexer->pos < lexer->size) {
        uint8_t c = lexer->data[lexer->pos++];
        if (c == '\\') {
            uint8_t escape;
            if (lexer->pos >= lexer->size) {
                return;
            }
            escape = lexer->data[lexer->pos++];
            if (escape == 'n') {
                qw_pdf_string_put(token, '\n');
            } else if (escape == 'r') {
                qw_pdf_string_put(token, '\r');
            } else if (escape == 't') {
                qw_pdf_string_put(token, '\t');
            } else if (escape == 'b') {
                qw_pdf_string_put(token, '\b');
            } else if (escape == 'f') {
                qw_pdf_string_put(token, '\f');
            } else if (escape >= '0' && escape <= '7') {
                int value = escape - '0';
                int digits = 1;
                while (digits < 3 && lexer->pos < lexer->size &&
                       lexer->data[lexer->pos] >= '0' &&
                       lexer->data[lexer->pos] <= '7') {
                    value = value * 8 + (lexer->data[lexer->pos] - '0');
                    ++lexer->pos;
                    ++digits;
                }
                qw_pdf_string_put(token, (uint8_t)(value & 0xFF));
            } else if (escape == '\r') {
                if (lexer->pos < lexer->size &&
                    lexer->data[lexer->pos] == '\n') {
                    ++lexer->pos;
                }
            } else if (escape == '\n') {
                /* line continuation */
            } else {
                qw_pdf_string_put(token, escape);
            }
            continue;
        }
        if (c == '(') {
            ++depth;
            qw_pdf_string_put(token, c);
        } else if (c == ')') {
            if (depth <= 0) {
                return;
            }
            --depth;
            qw_pdf_string_put(token, c);
        } else {
            qw_pdf_string_put(token, c);
        }
    }
}

static void qw_pdf_lexer_hex(QwPdfLexer *lexer, QwPdfToken *token) {
    int high = -1;

    while (lexer->pos < lexer->size && lexer->data[lexer->pos] != '>') {
        int digit = qw_pdf_hex_digit(lexer->data[lexer->pos++]);
        if (digit < 0) {
            continue;
        }
        if (high < 0) {
            high = digit;
        } else {
            qw_pdf_string_put(token, (uint8_t)((high << 4) | digit));
            high = -1;
        }
    }
    if (high >= 0) {
        qw_pdf_string_put(token, (uint8_t)(high << 4));
    }
    if (lexer->pos < lexer->size) {
        ++lexer->pos;
    }
}

static int qw_pdf_lexer_next(QwPdfLexer *lexer, QwPdfToken *token) {
    uint8_t c;
    size_t start;

    memset(token, 0, sizeof(*token));
    qw_pdf_lexer_skip(lexer);
    if (lexer->pos >= lexer->size) {
        token->kind = QW_PDF_TOK_EOF;
        return 0;
    }
    c = lexer->data[lexer->pos];
    if (c == '(') {
        ++lexer->pos;
        qw_pdf_lexer_string(lexer, token);
        token->kind = QW_PDF_TOK_STRING;
        return 1;
    }
    if (c == '<') {
        if (lexer->pos + 1u < lexer->size &&
            lexer->data[lexer->pos + 1u] == '<') {
            lexer->pos += 2u;
        } else {
            ++lexer->pos;
            qw_pdf_lexer_hex(lexer, token);
            token->kind = QW_PDF_TOK_STRING;
            return 1;
        }
        token->kind = QW_PDF_TOK_OTHER;
        return 1;
    }
    if (c == '>' || c == ')' || c == ']' || c == '{' || c == '}') {
        ++lexer->pos;
        token->kind = QW_PDF_TOK_OTHER;
        return 1;
    }
    if (c == '[') {
        ++lexer->pos;
        token->kind = QW_PDF_TOK_OTHER;
        return 1;
    }
    if (c == '/') {
        ++lexer->pos;
        start = lexer->pos;
        while (lexer->pos < lexer->size &&
               !qw_pdf_is_space(lexer->data[lexer->pos]) &&
               !qw_pdf_is_delimiter(lexer->data[lexer->pos])) {
            ++lexer->pos;
        }
        {
            size_t length = lexer->pos - start;
            if (length > sizeof(token->text) - 1u) {
                length = sizeof(token->text) - 1u;
            }
            memcpy(token->text, lexer->data + start, length);
            token->text[length] = '\0';
        }
        token->kind = QW_PDF_TOK_NAME;
        return 1;
    }
    if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
        char buffer[64];
        size_t length = 0u;
        int has_digit = 0;
        int seen_dot = 0;

        while (lexer->pos < lexer->size && length < sizeof(buffer) - 1u) {
            uint8_t d = lexer->data[lexer->pos];
            if (d >= '0' && d <= '9') {
                has_digit = 1;
            } else if (d == '.') {
                if (seen_dot) {
                    break;
                }
                seen_dot = 1;
            } else if ((d == '+' || d == '-') && length == 0u) {
                /* sign handled below */
            } else if (!qw_pdf_is_space(d) && !qw_pdf_is_delimiter(d)) {
                break;
            } else {
                break;
            }
            buffer[length++] = (char)d;
            ++lexer->pos;
        }
        buffer[length] = '\0';
        if (!has_digit) {
            token->kind = QW_PDF_TOK_OTHER;
            return 1;
        }
        token->kind = QW_PDF_TOK_NUMBER;
        token->number = strtod(buffer, NULL);
        return 1;
    }
    start = lexer->pos;
    while (lexer->pos < lexer->size &&
           !qw_pdf_is_space(lexer->data[lexer->pos]) &&
           !qw_pdf_is_delimiter(lexer->data[lexer->pos])) {
        ++lexer->pos;
    }
    if (lexer->pos == start) {
        ++lexer->pos;
        token->kind = QW_PDF_TOK_OTHER;
        return 1;
    }
    {
        size_t length = lexer->pos - start;
        if (length > sizeof(token->text) - 1u) {
            length = sizeof(token->text) - 1u;
        }
        memcpy(token->text, lexer->data + start, length);
        token->text[length] = '\0';
    }
    token->kind = QW_PDF_TOK_OP;
    return 1;
}

static char *qw_pdf_render_strdup(const char *text) {
    size_t length;
    char *copy;

    if (text == NULL) {
        return NULL;
    }
    length = strlen(text);
    copy = (char *)malloc(length + 1u);
    if (copy != NULL) {
        memcpy(copy, text, length + 1u);
    }
    return copy;
}

static QwPdfRenderMatrix qw_pdf_identity(void) {
    QwPdfRenderMatrix matrix;
    matrix.a = 1.0;
    matrix.b = 0.0;
    matrix.c = 0.0;
    matrix.d = 1.0;
    matrix.e = 0.0;
    matrix.f = 0.0;
    return matrix;
}

static QwPdfRenderMatrix qw_pdf_multiply(QwPdfRenderMatrix left,
                                         QwPdfRenderMatrix right) {
    QwPdfRenderMatrix result;
    result.a = left.a * right.a + left.b * right.c;
    result.b = left.a * right.b + left.b * right.d;
    result.c = left.c * right.a + left.d * right.c;
    result.d = left.c * right.b + left.d * right.d;
    result.e = left.e * right.a + left.f * right.c + right.e;
    result.f = left.e * right.b + left.f * right.d + right.f;
    return result;
}

static QwPdfRenderOp *qw_pdf_emit(QwPdfInterpreter *interpreter,
                                  uint32_t kind) {
    QwPdfRenderOp *op;

    if (interpreter->oc_hidden > 0) {
        return NULL;
    }
    if (interpreter->op_count >= QW_PDF_MAX_OPS) {
        interpreter->stop = 1;
        return NULL;
    }
    if (interpreter->op_count == interpreter->op_capacity) {
        size_t next = interpreter->op_capacity == 0u
                          ? 64u
                          : interpreter->op_capacity * 2u;
        QwPdfRenderOp *grown = (QwPdfRenderOp *)realloc(
            interpreter->ops, next * sizeof(QwPdfRenderOp));
        if (grown == NULL) {
            interpreter->stop = 1;
            return NULL;
        }
        interpreter->ops = grown;
        interpreter->op_capacity = next;
    }
    op = &interpreter->ops[interpreter->op_count++];
    memset(op, 0, sizeof(*op));
    op->kind = kind;
    op->size = (uint32_t)sizeof(QwPdfRenderOp);
    op->ctm = interpreter->state.ctm;
    return op;
}

static int qw_pdf_operand(QwPdfInterpreter *interpreter, size_t index,
                          double *out) {
    if (index >= interpreter->operand_count) {
        return 0;
    }
    *out = interpreter->operands[interpreter->operand_count - 1u - index];
    return 1;
}

static void qw_pdf_reset_path(QwPdfInterpreter *interpreter) {
    interpreter->path_open = 0;
    interpreter->pending_clip = 0;
    interpreter->pending_clip_rule = QW_PDF_FILL_RULE_NONZERO;
}

static void qw_pdf_paint_begin(QwPdfInterpreter *interpreter) {
    if (!interpreter->path_open) {
        return;
    }
    if (interpreter->pending_clip) {
        QwPdfRenderOp *clip = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CLIP);
        if (clip != NULL) {
            clip->data.paint.rule = interpreter->pending_clip_rule;
        }
        interpreter->pending_clip = 0;
    }
}

static void qw_pdf_emit_fill(QwPdfInterpreter *interpreter, int rule) {
    QwPdfRenderOp *op;
    qw_pdf_paint_begin(interpreter);
    op = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_FILL);
    if (op != NULL) {
        op->data.paint.rule = rule;
        op->data.paint.pattern_index = interpreter->current_pattern;
    }
}

static void qw_pdf_emit_stroke(QwPdfInterpreter *interpreter) {
    QwPdfRenderOp *op;
    qw_pdf_paint_begin(interpreter);
    op = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_STROKE);
    if (op != NULL) {
        op->data.paint.pattern_index = interpreter->current_pattern;
    }
}

static void qw_pdf_set_color(QwPdfInterpreter *interpreter, int fill,
                             double r, double g, double b) {
    QwPdfRenderOp *op = qw_pdf_emit(
        interpreter, fill ? QW_PDF_RENDER_OP_SET_FILL_COLOR
                          : QW_PDF_RENDER_OP_SET_STROKE_COLOR);
    double *target = fill ? interpreter->state.fill : interpreter->state.stroke;
    if (r < 0.0) r = 0.0;
    if (g < 0.0) g = 0.0;
    if (b < 0.0) b = 0.0;
    if (r > 1.0) r = 1.0;
    if (g > 1.0) g = 1.0;
    if (b > 1.0) b = 1.0;
    target[0] = r;
    target[1] = g;
    target[2] = b;
    if (op != NULL) {
        op->data.color.r = r;
        op->data.color.g = g;
        op->data.color.b = b;
    }
}

static void qw_pdf_cmyk(double c, double m, double y, double k,
                        double *out_r, double *out_g, double *out_b) {
    *out_r = (1.0 - c) * (1.0 - k);
    *out_g = (1.0 - m) * (1.0 - k);
    *out_b = (1.0 - y) * (1.0 - k);
}


static QwPdfRenderMatrix qw_pdf_translate(double tx, double ty) {
    QwPdfRenderMatrix matrix = {1.0, 0.0, 0.0, 1.0, tx, ty};
    return matrix;
}

static int qw_pdf_ensure_text_capacity(QwPdfInterpreter *interpreter) {
    if (interpreter->text_count < interpreter->text_capacity) {
        return 1;
    }
    {
        size_t next = interpreter->text_capacity == 0u
                          ? 8u
                          : interpreter->text_capacity * 2u;
        QwPdfRenderTextEntry *grown = (QwPdfRenderTextEntry *)realloc(
            interpreter->texts, next * sizeof(QwPdfRenderTextEntry));
        if (grown == NULL) {
            interpreter->stop = 1;
            return 0;
        }
        interpreter->texts = grown;
        interpreter->text_capacity = next;
    }
    return 1;
}

static int qw_pdf_append_string(QwPdfInterpreter *interpreter,
                                const char *text, size_t length,
                                uint32_t *out_offset, uint32_t *out_length) {
    size_t needed = interpreter->strings_size + length;
    if (needed > interpreter->strings_capacity) {
        size_t next = interpreter->strings_capacity == 0u
                          ? 256u
                          : interpreter->strings_capacity;
        while (next < needed) {
            next *= 2u;
        }
        {
            char *grown = (char *)realloc(interpreter->strings, next);
            if (grown == NULL) {
                interpreter->stop = 1;
                return 0;
            }
            interpreter->strings = grown;
            interpreter->strings_capacity = next;
        }
    }
    if (length > 0u) {
        memcpy(interpreter->strings + interpreter->strings_size, text, length);
    }
    *out_offset = (uint32_t)interpreter->strings_size;
    *out_length = (uint32_t)length;
    interpreter->strings_size += length;
    return 1;
}

static void qw_pdf_interpret_stream(QwPdfInterpreter *interpreter,
                                    const uint8_t *data, size_t size);


static uint32_t qw_pdf_render_font_index(QwPdfInterpreter *interpreter,
                                         const QwPdfViewScope *scope,
                                         const char *font_name,
                                         const QwPdfViewFontProgram *program) {
    size_t i;
    QwPdfRenderFontEntry *grown;
    if (interpreter->doc == NULL || scope == NULL || font_name == NULL) {
        return UINT32_MAX;
    }
    for (i = 0u; i < interpreter->font_count; ++i) {
        if (interpreter->fonts[i].data != NULL &&
            strcmp(interpreter->fonts[i].name, font_name) == 0 &&
            interpreter->fonts[i].scope == (const void *)scope) {
            return (uint32_t)i;
        }
    }
    grown = (QwPdfRenderFontEntry *)realloc(
        interpreter->fonts,
        (interpreter->font_count + 1u) * sizeof(QwPdfRenderFontEntry));
    if (grown == NULL) {
        return UINT32_MAX;
    }
    interpreter->fonts = grown;
    memset(&interpreter->fonts[interpreter->font_count], 0,
           sizeof(QwPdfRenderFontEntry));
    {
        QwPdfRenderFontEntry *entry = &interpreter->fonts[interpreter->font_count];
        entry->data = (uint8_t *)malloc(program->size == 0u ? 1u
                                                            : program->size);
        if (entry->data == NULL) {
            return UINT32_MAX;
        }
        if (program->size != 0u) {
            memcpy(entry->data, program->data, program->size);
        }
        entry->size = program->size;
        entry->is_cff = program->is_cff;
        entry->units_per_em = program->units_per_em;
        snprintf(entry->name, sizeof(entry->name), "%.63s", font_name);
        entry->scope = (const void *)scope;
    }
    ++interpreter->font_count;
    return (uint32_t)(interpreter->font_count - 1u);
}

static int qw_pdf_render_append_glyphs(QwPdfInterpreter *interpreter,
                                       const QwPdfViewGlyph *glyphs,
                                       size_t count, uint32_t *out_offset) {
    QwPdfRenderGlyph *grown;
    size_t i;
    if (count == 0u) {
        *out_offset = (uint32_t)interpreter->glyph_count;
        return 1;
    }
    grown = (QwPdfRenderGlyph *)realloc(
        interpreter->glyphs,
        (interpreter->glyph_count + count) * sizeof(QwPdfRenderGlyph));
    if (grown == NULL) {
        return 0;
    }
    interpreter->glyphs = grown;
    *out_offset = (uint32_t)interpreter->glyph_count;
    for (i = 0u; i < count; ++i) {
        interpreter->glyphs[interpreter->glyph_count + i].gid = glyphs[i].gid;
        interpreter->glyphs[interpreter->glyph_count + i].advance =
            glyphs[i].advance;
    }
    interpreter->glyph_count += count;
    return 1;
}

static void qw_pdf_show_text(QwPdfInterpreter *interpreter, const uint8_t *bytes,
                             size_t length) {
    char utf8[1024];
    size_t length_utf8 = 0u;
    size_t i;
    uint32_t text_offset = 0u;
    uint32_t text_length = 0u;
    uint32_t font_offset = 0u;
    uint32_t font_length = 0u;
    uint32_t raw_offset = 0u;
    uint32_t raw_length = 0u;
    QwPdfRenderTextEntry *entry;
    QwPdfRenderOp *op;
    uint32_t color;
    uint32_t run_font_index = UINT32_MAX;
    uint32_t run_glyph_offset = 0u;
    uint32_t run_glyph_count = 0u;

    if (!interpreter->text_active || length == 0u) {
        return;
    }
    {
        int is_type3 = 0;
        if (interpreter->doc != NULL && interpreter->font_name[0] != '\0' &&
            qw_pdf_view_font_is_type3(interpreter->doc, interpreter->page_index,
                                      interpreter->font_name,
                                      &is_type3) == QW_STATUS_OK &&
            is_type3) {
            double size = interpreter->font_size > 0.0 ? interpreter->font_size
                                                       : 10.0;
            double offset = 0.0;
            size_t code_index;
            for (code_index = 0u; code_index < length; ++code_index) {
                uint32_t code = bytes[code_index];
                QwPdfViewType3Glyph glyph;
                QwPdfRenderMatrix font_matrix;
                QwPdfRenderMatrix size_matrix;
                QwPdfRenderMatrix text_matrix;
                QwPdfRenderMatrix matrix;
                QwPdfRenderMatrix saved_ctm;
                uint16_t advance = 0u;
                memset(&glyph, 0, sizeof(glyph));
                if (interpreter->text_render_mode == 3) {
                    glyph.content = NULL;
                    glyph.size = 0u;
                } else if (qw_pdf_view_type3_glyph(interpreter->doc,
                                            interpreter->page_index,
                                            interpreter->font_name, code,
                                            &glyph) == QW_STATUS_OK) {
                    font_matrix.a = glyph.has_matrix ? glyph.matrix[0] : 0.001;
                    font_matrix.b = glyph.has_matrix ? glyph.matrix[1] : 0.0;
                    font_matrix.c = glyph.has_matrix ? glyph.matrix[2] : 0.0;
                    font_matrix.d = glyph.has_matrix ? glyph.matrix[3] : 0.001;
                    font_matrix.e = glyph.has_matrix ? glyph.matrix[4] : 0.0;
                    font_matrix.f = glyph.has_matrix ? glyph.matrix[5] : 0.0;
                    size_matrix.a = size;
                    size_matrix.b = 0.0;
                    size_matrix.c = 0.0;
                    size_matrix.d = size;
                    size_matrix.e = 0.0;
                    size_matrix.f = 0.0;
                    text_matrix = qw_pdf_multiply(
                        qw_pdf_translate(offset, 0.0), interpreter->tm);
                    matrix = qw_pdf_multiply(font_matrix, size_matrix);
                    matrix = qw_pdf_multiply(matrix, text_matrix);
                    matrix = qw_pdf_multiply(matrix, interpreter->state.ctm);
                    saved_ctm = interpreter->state.ctm;
                    interpreter->state.ctm = matrix;
                    qw_pdf_interpret_stream(interpreter, glyph.content,
                                            glyph.size);
                    interpreter->state.ctm = saved_ctm;
                    if (interpreter->stop) {
                        break;
                    }
                }
                if (qw_pdf_view_font_advance(interpreter->doc,
                                             interpreter->page_index,
                                             interpreter->font_name, code,
                                             &advance) == QW_STATUS_OK) {
                    offset += (double)advance / 1000.0 * size;
                } else {
                    offset += 0.5 * size;
                }
            }
            interpreter->tm.e += offset;
            return;
        }
    }
    /* Resolve the glyphs first: custom subset codes (0x01..0x0B and friends)
     * are drawable even though they do not form printable UTF-8, so the
     * readable string below is a projection and never a precondition. */
    if (interpreter->doc != NULL && interpreter->scope_depth > 0u) {
        QwPdfViewFontProgram program;
        QwPdfViewGlyph *glyphs = NULL;
        size_t count = 0u;
        memset(&program, 0, sizeof(program));
        if (qw_pdf_view_text_run_in_scope(
                interpreter->doc,
                interpreter->scopes[interpreter->scope_depth - 1u],
                interpreter->font_name, bytes, length, &program, &glyphs,
                &count) == QW_STATUS_OK) {
            run_font_index = qw_pdf_render_font_index(
                interpreter, interpreter->scopes[interpreter->scope_depth - 1u],
                interpreter->font_name, &program);
            if (qw_pdf_render_append_glyphs(interpreter, glyphs, count,
                                            &run_glyph_offset)) {
                run_glyph_count = (uint32_t)count;
            }
            free(glyphs);
        }
    }
    for (i = 0u; i < length && length_utf8 + 2u < sizeof(utf8); ++i) {
        uint8_t byte = bytes[i];
        if (byte < 0x20u && byte != 0x09u) {
            continue;
        }
        if (byte < 0x80u) {
            utf8[length_utf8++] = (char)byte;
        } else {
            utf8[length_utf8++] = (char)(0xC0u | (byte >> 6));
            utf8[length_utf8++] = (char)(0x80u | (byte & 0x3Fu));
        }
    }
    if (length_utf8 == 0u && run_glyph_count == 0u) {
        return;
    }
    if (!qw_pdf_append_string(interpreter, utf8, length_utf8, &text_offset,
                              &text_length)) {
        return;
    }
    if (interpreter->font_name[0] != '\0') {
        qw_pdf_append_string(interpreter, interpreter->font_name,
                             strlen(interpreter->font_name), &font_offset,
                             &font_length);
    }
    qw_pdf_append_string(interpreter, (const char *)bytes, length,
                         &raw_offset, &raw_length);
    interpreter->pending_font_index = run_font_index;
    interpreter->pending_glyph_offset = run_glyph_offset;
    interpreter->pending_glyph_count = run_glyph_count;
    if (!qw_pdf_ensure_text_capacity(interpreter)) {
        return;
    }
    entry = &interpreter->texts[interpreter->text_count];
    entry->offset = text_offset;
    entry->length = text_length;
    entry->font_offset = font_offset;
    entry->font_length = font_length;
    entry->raw_offset = raw_offset;
    entry->raw_length = raw_length;
    entry->mode = (uint8_t)interpreter->text_render_mode;
    entry->stroke_color = 0xFF000000u |
                          ((uint32_t)(interpreter->state.stroke[0] * 255.0) &
                           0xFFu) << 16 |
                          ((uint32_t)(interpreter->state.stroke[1] * 255.0) &
                           0xFFu) << 8 |
                          ((uint32_t)(interpreter->state.stroke[2] * 255.0) &
                           0xFFu);
    entry->stroke_width = interpreter->state.line_width;
    entry->font_index = interpreter->pending_font_index;
    entry->glyph_offset = interpreter->pending_glyph_offset;
    entry->glyph_count = interpreter->pending_glyph_count;
    op = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_TEXT);
    if (op == NULL) {
        return;
    }
    color = 0xFF000000u |
            ((uint32_t)(interpreter->state.fill[0] * 255.0) & 0xFFu) << 16 |
            ((uint32_t)(interpreter->state.fill[1] * 255.0) & 0xFFu) << 8 |
            ((uint32_t)(interpreter->state.fill[2] * 255.0) & 0xFFu);
    op->data.text.x = interpreter->tm.e;
    op->data.text.y = interpreter->tm.f;
    op->data.text.size =
        interpreter->font_size > 0.0 ? interpreter->font_size : 10.0;
    op->data.text.color = color;
    op->data.text.text_index = (uint32_t)interpreter->text_count;
    op->data.text.matrix = interpreter->tm;
    ++interpreter->text_count;
    {
        double advance = 0.0;
        QwStatus width_status = QW_STATUS_ERR_UNSUPPORTED;
        if (interpreter->doc != NULL && interpreter->scope_depth > 0u) {
            width_status = qw_pdf_view_text_width_in_scope(
                interpreter->doc,
                interpreter->scopes[interpreter->scope_depth - 1u],
                interpreter->font_name, op->data.text.size, bytes, length,
                &advance);
        }
        if (width_status == QW_STATUS_OK) {
            interpreter->tm.e += advance;
        } else {
            interpreter->tm.e += 0.5 * op->data.text.size * (double)length_utf8;
        }
    }
}


static int qw_pdf_ensure_image_capacity(QwPdfInterpreter *interpreter) {
    if (interpreter->image_count < interpreter->image_capacity) {
        return 1;
    }
    {
        size_t next = interpreter->image_capacity == 0u
                          ? 4u
                          : interpreter->image_capacity * 2u;
        QwPdfRenderImageEntry *grown = (QwPdfRenderImageEntry *)realloc(
            interpreter->images, next * sizeof(QwPdfRenderImageEntry));
        if (grown == NULL) {
            interpreter->stop = 1;
            return 0;
        }
        interpreter->images = grown;
        interpreter->image_capacity = next;
    }
    return 1;
}

static void qw_pdf_emit_image(QwPdfInterpreter *interpreter,
                              const char *name) {
    size_t i;

    if (interpreter->page_images == NULL || name == NULL ||
        name[0] == '\0') {
        return;
    }
    for (i = 0u; i < interpreter->page_images->count; ++i) {
        const QwPdfViewImage *source = &interpreter->page_images->items[i];
        QwPdfRenderImageEntry *entry;
        QwPdfRenderOp *op;

        if (!source->visible) {
            continue;
        }
        if (source->name == NULL || strcmp(source->name, name) != 0) {
            continue;
        }
        if (source->data == NULL || source->size == 0u) {
            return;
        }
        if (!qw_pdf_ensure_image_capacity(interpreter)) {
            return;
        }
        entry = &interpreter->images[interpreter->image_count];
        memset(entry, 0, sizeof(*entry));
        entry->data = (const uint8_t *)malloc(source->size);
        if (entry->data == NULL) {
            interpreter->stop = 1;
            return;
        }
        memcpy((void *)entry->data, source->data, source->size);
        entry->size = source->size;
        entry->media_type = qw_pdf_render_strdup(source->media_type);
        entry->width = source->width;
        entry->height = source->height;
        entry->bits_per_component = source->bits_per_component;
        entry->color_components = source->color_components;
        entry->mask = NULL;
        entry->mask_size = 0u;
        entry->mask_width = 0u;
        entry->mask_height = 0u;
        entry->has_decode = source->has_decode;
        memcpy(entry->decode, source->decode, sizeof(entry->decode));
        entry->flip_x = interpreter->state.ctm.a < 0.0 ? 1 : 0;
        entry->flip_y = interpreter->state.ctm.d < 0.0 ? 1 : 0;
        if (source->mask != NULL && source->mask_size > 0u) {
            uint8_t *mask_copy = (uint8_t *)malloc(source->mask_size);
            if (mask_copy != NULL) {
                memcpy(mask_copy, source->mask, source->mask_size);
                entry->mask = mask_copy;
                entry->mask_size = source->mask_size;
                entry->mask_width = source->mask_width;
                entry->mask_height = source->mask_height;
            }
        }
        op = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_IMAGE);
        if (op == NULL) {
            free((void *)entry->data);
            free((void *)entry->media_type);
            return;
        }
        op->data.image.x = 0.0;
        op->data.image.y = 0.0;
        op->data.image.width = 1.0;
        op->data.image.height = 1.0;
        op->data.image.image_index = (uint32_t)interpreter->image_count;
        ++interpreter->image_count;
        return;
    }
    if (interpreter->doc != NULL && interpreter->scope_depth > 0u) {
        QwPdfViewImage image;
        QwPdfRenderImageEntry *entry;
        QwPdfRenderOp *op;
        QwStatus status = qw_pdf_view_image_in_scope(
            interpreter->doc,
            interpreter->scopes[interpreter->scope_depth - 1u], name, &image);
        if (status != QW_STATUS_OK) {
            return;
        }
        if (!image.visible) {
            qw_pdf_view_image_free(&image);
            return;
        }
        if (!qw_pdf_ensure_image_capacity(interpreter)) {
            qw_pdf_view_image_free(&image);
            return;
        }
        entry = &interpreter->images[interpreter->image_count];
        memset(entry, 0, sizeof(*entry));
        entry->data = (const uint8_t *)malloc(image.size);
        if (entry->data == NULL) {
            qw_pdf_view_image_free(&image);
            interpreter->stop = 1;
            return;
        }
        memcpy((void *)entry->data, image.data, image.size);
        entry->size = image.size;
        entry->media_type = qw_pdf_render_strdup(image.media_type);
        entry->width = image.width;
        entry->height = image.height;
        entry->bits_per_component = image.bits_per_component;
        entry->color_components = image.color_components;
        qw_pdf_view_image_free(&image);
        op = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_IMAGE);
        if (op == NULL) {
            free((void *)entry->data);
            free((void *)entry->media_type);
            return;
        }
        op->data.image.x = 0.0;
        op->data.image.y = 0.0;
        op->data.image.width = 1.0;
        op->data.image.height = 1.0;
        op->data.image.image_index = (uint32_t)interpreter->image_count;
        ++interpreter->image_count;
    }
}


static void qw_pdf_interpret_stream(QwPdfInterpreter *interpreter,
                                    const uint8_t *data, size_t size);


static void qw_pdf_emit_bbox_clip(QwPdfInterpreter *interpreter,
                                  const QwPdfViewBox *box) {
    QwPdfRenderOp *rect;
    if (box == NULL || box->x1 <= box->x0 || box->y1 <= box->y0) {
        return;
    }
    rect = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_RECT);
    if (rect == NULL) {
        return;
    }
    rect->data.rect.x = box->x0;
    rect->data.rect.y = box->y0;
    rect->data.rect.width = box->x1 - box->x0;
    rect->data.rect.height = box->y1 - box->y0;
    interpreter->path_open = 1;
    interpreter->pending_clip = 1;
    interpreter->pending_clip_rule = QW_PDF_FILL_RULE_NONZERO;
    qw_pdf_paint_begin(interpreter);
    interpreter->path_open = 0;
    interpreter->pending_clip = 0;
}

static void qw_pdf_emit_form(QwPdfInterpreter *interpreter,
                             const char *name) {
    size_t i;

    if (interpreter->forms == NULL || name == NULL || name[0] == '\0' ||
        interpreter->form_depth >= 16u ||
        interpreter->depth >= QW_PDF_MAX_DEPTH) {
        return;
    }
    for (i = 0u; i < interpreter->forms->count; ++i) {
        const QwPdfViewForm *form = &interpreter->forms->items[i];
        QwPdfRenderMatrix matrix;

        if (!form->visible) {
            continue;
        }
        if (form->content == NULL || form->name == NULL ||
            strcmp(form->name, name) != 0) {
            continue;
        }
        (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_SAVE);
        interpreter->stack[interpreter->depth++] = interpreter->state;
        if (form->has_matrix) {
            matrix.a = form->matrix.a;
            matrix.b = form->matrix.b;
            matrix.c = form->matrix.c;
            matrix.d = form->matrix.d;
            matrix.e = form->matrix.e;
            matrix.f = form->matrix.f;
            interpreter->state.ctm =
                qw_pdf_multiply(matrix, interpreter->state.ctm);
        }
        ++interpreter->form_depth;
        {
            QwPdfViewScope *child = NULL;
            const QwPdfViewScope *parent =
                interpreter->scope_depth > 0u
                    ? interpreter->scopes[interpreter->scope_depth - 1u]
                    : NULL;
            int pushed = 0;
            if (interpreter->scope_depth < 16u && interpreter->doc != NULL &&
                qw_pdf_view_scope_form(interpreter->doc,
                                       interpreter->page_index, parent,
                                       form->name, &child) == QW_STATUS_OK) {
                interpreter->scopes[interpreter->scope_depth++] = child;
                pushed = 1;
            }
            qw_pdf_emit_bbox_clip(interpreter, &form->bbox);
            if (form->has_group) {
                QwPdfRenderOp *group = qw_pdf_emit(
                    interpreter, QW_PDF_RENDER_OP_GROUP_BEGIN);
                if (group != NULL) {
                    group->data.group.isolated = form->group_isolated;
                    group->data.group.knockout = form->group_knockout;
                }
            }
            qw_pdf_interpret_stream(interpreter, form->content,
                                    form->content_size);
            if (form->has_group) {
                (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_GROUP_END);
            }
            if (pushed) {
                --interpreter->scope_depth;
                qw_pdf_view_scope_free(child);
            }
        }
        --interpreter->form_depth;
        interpreter->state = interpreter->stack[--interpreter->depth];
        return;
    }
}

static void qw_pdf_interpret_stream(QwPdfInterpreter *interpreter,
                                    const uint8_t *data, size_t size) {
    QwPdfLexer lexer;
    QwPdfToken token;

    lexer.data = data;
    lexer.size = size;
    lexer.pos = 0u;
    while (!interpreter->stop && qw_pdf_lexer_next(&lexer, &token)) {
        if (token.kind == QW_PDF_TOK_NUMBER) {
            if (interpreter->in_array) {
                if (interpreter->element_count < 64u) {
                    interpreter->elements[interpreter->element_count].is_number = 1;
                    interpreter->elements[interpreter->element_count].number =
                        token.number;
                    ++interpreter->element_count;
                }
                continue;
            }
            if (interpreter->operand_count < QW_PDF_MAX_OPERANDS) {
                interpreter->operands[interpreter->operand_count++] =
                    token.number;
            }
            continue;
        }
        if (token.kind == QW_PDF_TOK_NAME) {
            size_t name_length = strlen(token.text);
            if (name_length > sizeof(interpreter->pending_name) - 1u) {
                name_length = sizeof(interpreter->pending_name) - 1u;
            }
            memcpy(interpreter->pending_name, token.text, name_length);
            interpreter->pending_name[name_length] = '\0';
            interpreter->has_pending_name = 1;
            continue;
        }
        if (token.kind == QW_PDF_TOK_STRING) {
            if (interpreter->in_array) {
                if (interpreter->element_count < 64u) {
                    size_t copy = token.length;
                    if (copy > sizeof(interpreter->elements[0].bytes)) {
                        copy = sizeof(interpreter->elements[0].bytes);
                    }
                    memcpy(interpreter->elements[interpreter->element_count].bytes,
                           token.bytes, copy);
                    interpreter->elements[interpreter->element_count].is_number = 0;
                    interpreter->elements[interpreter->element_count].length = copy;
                    ++interpreter->element_count;
                }
            } else {
                if (token.length <= sizeof(interpreter->pending_string)) {
                    memcpy(interpreter->pending_string, token.bytes,
                           token.length);
                    interpreter->pending_length = token.length;
                }
            }
            continue;
        }
        if (token.kind == QW_PDF_TOK_OTHER) {
            if (strcmp(token.text, "[") == 0) {
                interpreter->in_array = 1;
                interpreter->element_count = 0u;
            } else if (strcmp(token.text, "]") == 0) {
                interpreter->in_array = 0;
            }
            continue;
        }
        if (token.kind != QW_PDF_TOK_OP) {
            continue;
        }
        if (strcmp(token.text, "q") == 0) {
            if (interpreter->depth < QW_PDF_MAX_DEPTH) {
                interpreter->stack[interpreter->depth++] = interpreter->state;
                (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_SAVE);
            }
        } else if (strcmp(token.text, "Q") == 0) {
            if (interpreter->depth > 0u) {
                interpreter->state = interpreter->stack[--interpreter->depth];
                (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_RESTORE);
            }
        } else if (strcmp(token.text, "cm") == 0) {
            double a, b, c, d, e, f;
            if (qw_pdf_operand(interpreter, 0u, &f) &&
                qw_pdf_operand(interpreter, 1u, &e) &&
                qw_pdf_operand(interpreter, 2u, &d) &&
                qw_pdf_operand(interpreter, 3u, &c) &&
                qw_pdf_operand(interpreter, 4u, &b) &&
                qw_pdf_operand(interpreter, 5u, &a)) {
                QwPdfRenderMatrix matrix;
                QwPdfRenderOp *op = qw_pdf_emit(
                    interpreter, QW_PDF_RENDER_OP_SET_TRANSFORM);
                matrix.a = a;
                matrix.b = b;
                matrix.c = c;
                matrix.d = d;
                matrix.e = e;
                matrix.f = f;
                interpreter->state.ctm =
                    qw_pdf_multiply(matrix, interpreter->state.ctm);
                if (op != NULL) {
                    op->data.transform.matrix = interpreter->state.ctm;
                }
            }
        } else if (strcmp(token.text, "w") == 0) {
            double width;
            if (qw_pdf_operand(interpreter, 0u, &width)) {
                QwPdfRenderOp *op = qw_pdf_emit(
                    interpreter, QW_PDF_RENDER_OP_SET_LINE_WIDTH);
                if (width < 0.0) width = 0.0;
                interpreter->state.line_width = width;
                if (op != NULL) {
                    op->data.line.width = width;
                }
            }
        } else if (strcmp(token.text, "RG") == 0 || strcmp(token.text, "rg") == 0) {
            double r, g, b;
            if (qw_pdf_operand(interpreter, 0u, &b) &&
                qw_pdf_operand(interpreter, 1u, &g) &&
                qw_pdf_operand(interpreter, 2u, &r)) {
                qw_pdf_set_color(interpreter,
                                 token.text[0] >= 'a' && token.text[0] <= 'z',
                                 r, g, b);
            }
        } else if (strcmp(token.text, "G") == 0 || strcmp(token.text, "g") == 0) {
            double v;
            if (qw_pdf_operand(interpreter, 0u, &v)) {
                qw_pdf_set_color(interpreter,
                                 token.text[0] >= 'a' && token.text[0] <= 'z',
                                 v, v, v);
            }
        } else if (strcmp(token.text, "K") == 0 || strcmp(token.text, "k") == 0) {
            double c, m, y, k, r, g, b;
            if (qw_pdf_operand(interpreter, 0u, &k) &&
                qw_pdf_operand(interpreter, 1u, &y) &&
                qw_pdf_operand(interpreter, 2u, &m) &&
                qw_pdf_operand(interpreter, 3u, &c)) {
                qw_pdf_cmyk(c, m, y, k, &r, &g, &b);
                qw_pdf_set_color(interpreter,
                                 token.text[0] >= 'a' && token.text[0] <= 'z',
                                 r, g, b);
            }
        } else if (strcmp(token.text, "BDC") == 0) {
            int visible = 1;
            if (interpreter->has_pending_name &&
                interpreter->scope_depth > 0u &&
                qw_pdf_view_oc_visible_in_scope(
                    interpreter->doc,
                    interpreter->scopes[interpreter->scope_depth - 1u],
                    interpreter->pending_name, &visible) == QW_STATUS_OK &&
                !visible) {
                ++interpreter->oc_hidden;
            }
        } else if (strcmp(token.text, "EMC") == 0) {
            if (interpreter->oc_hidden > 0) {
                --interpreter->oc_hidden;
            }
        } else if (strcmp(token.text, "BT") == 0) {
            interpreter->text_active = 1;
            interpreter->tm = qw_pdf_identity();
            interpreter->tlm = interpreter->tm;
        } else if (strcmp(token.text, "ET") == 0) {
            interpreter->text_active = 0;
        } else if (strcmp(token.text, "Tf") == 0) {
            double font_size = 0.0;
            if (interpreter->has_pending_name &&
                qw_pdf_operand(interpreter, 0u, &font_size)) {
                size_t name_length = strlen(interpreter->pending_name);
                if (name_length >= sizeof(interpreter->font_name)) {
                    name_length = sizeof(interpreter->font_name) - 1u;
                }
                memcpy(interpreter->font_name, interpreter->pending_name,
                       name_length);
                interpreter->font_name[name_length] = '\0';
                interpreter->font_size = font_size;
            }
        } else if (strcmp(token.text, "Td") == 0 ||
                   strcmp(token.text, "TD") == 0) {
            double tx, ty;
            if (qw_pdf_operand(interpreter, 0u, &ty) &&
                qw_pdf_operand(interpreter, 1u, &tx)) {
                interpreter->tlm =
                    qw_pdf_multiply(qw_pdf_translate(tx, ty),
                                    interpreter->tlm);
                interpreter->tm = interpreter->tlm;
                if (strcmp(token.text, "TD") == 0) {
                    interpreter->leading = -ty;
                }
            }
        } else if (strcmp(token.text, "Tm") == 0) {
            double a, b, c, d, e, f;
            if (qw_pdf_operand(interpreter, 0u, &f) &&
                qw_pdf_operand(interpreter, 1u, &e) &&
                qw_pdf_operand(interpreter, 2u, &d) &&
                qw_pdf_operand(interpreter, 3u, &c) &&
                qw_pdf_operand(interpreter, 4u, &b) &&
                qw_pdf_operand(interpreter, 5u, &a)) {
                interpreter->tm.a = a;
                interpreter->tm.b = b;
                interpreter->tm.c = c;
                interpreter->tm.d = d;
                interpreter->tm.e = e;
                interpreter->tm.f = f;
                interpreter->tlm = interpreter->tm;
            }
        } else if (strcmp(token.text, "T*") == 0) {
            interpreter->tlm =
                qw_pdf_multiply(qw_pdf_translate(0.0, -interpreter->leading),
                                interpreter->tlm);
            interpreter->tm = interpreter->tlm;
        } else if (strcmp(token.text, "TL") == 0) {
            double leading = 0.0;
            if (qw_pdf_operand(interpreter, 0u, &leading)) {
                interpreter->leading = leading;
            }
        } else if (strcmp(token.text, "Tj") == 0) {
            qw_pdf_show_text(interpreter, interpreter->pending_string,
                             interpreter->pending_length);
        } else if (strcmp(token.text, "TJ") == 0) {
            size_t element;
            double font_size = interpreter->font_size > 0.0
                                   ? interpreter->font_size
                                   : 10.0;
            for (element = 0u; element < interpreter->element_count;
                 ++element) {
                if (interpreter->elements[element].is_number) {
                    interpreter->tm.e -= interpreter->elements[element].number /
                                         1000.0 * font_size;
                } else {
                    qw_pdf_show_text(interpreter,
                                     interpreter->elements[element].bytes,
                                     interpreter->elements[element].length);
                }
            }
        } else if (strcmp(token.text, "'") == 0) {
            interpreter->tlm =
                qw_pdf_multiply(qw_pdf_translate(0.0, -interpreter->leading),
                                interpreter->tlm);
            interpreter->tm = interpreter->tlm;
            qw_pdf_show_text(interpreter, interpreter->pending_string,
                             interpreter->pending_length);
        } else if (strcmp(token.text, "\"") == 0) {
            double word_spacing = 0.0;
            double char_spacing = 0.0;
            (void)qw_pdf_operand(interpreter, 2u, &word_spacing);
            (void)qw_pdf_operand(interpreter, 1u, &char_spacing);
            interpreter->tlm =
                qw_pdf_multiply(qw_pdf_translate(0.0, -interpreter->leading),
                                interpreter->tlm);
            interpreter->tm = interpreter->tlm;
            qw_pdf_show_text(interpreter, interpreter->pending_string,
                             interpreter->pending_length);
        } else if (strcmp(token.text, "scn") == 0 ||
                   strcmp(token.text, "SCN") == 0) {
            if (interpreter->has_pending_name) {
                qw_pdf_emit_pattern(interpreter, interpreter->pending_name,
                                    interpreter->operands,
                                    interpreter->operand_count);
            } else {
                interpreter->current_pattern = -1;
            }
        } else if (strcmp(token.text, "g") == 0 ||
                   strcmp(token.text, "G") == 0 ||
                   strcmp(token.text, "rg") == 0 ||
                   strcmp(token.text, "RG") == 0 ||
                   strcmp(token.text, "k") == 0 ||
                   strcmp(token.text, "K") == 0 ||
                   strcmp(token.text, "sc") == 0 ||
                   strcmp(token.text, "SC") == 0) {
            interpreter->current_pattern = -1;
        } else if (strcmp(token.text, "gs") == 0) {
            if (interpreter->has_pending_name && interpreter->doc != NULL &&
                interpreter->scope_depth > 0u) {
                QwPdfViewExtGState state;
                if (qw_pdf_view_extgstate_in_scope(
                        interpreter->doc,
                        interpreter->scopes[interpreter->scope_depth - 1u],
                        interpreter->pending_name, &state) == QW_STATUS_OK) {
                    QwPdfRenderOp *op = qw_pdf_emit(
                        interpreter, QW_PDF_RENDER_OP_SET_FILL_ALPHA);
                    if (op != NULL) {
                        op->data.alpha.alpha = state.fill_alpha;
                    }
                    op = qw_pdf_emit(interpreter,
                                     QW_PDF_RENDER_OP_SET_STROKE_ALPHA);
                    if (op != NULL) {
                        op->data.alpha.alpha = state.stroke_alpha;
                    }
                    op = qw_pdf_emit(interpreter,
                                     QW_PDF_RENDER_OP_SET_BLEND_MODE);
                    if (op != NULL) {
                        op->data.blend.mode =
                            qw_pdf_blend_mode_from_name(state.blend_mode);
                    }
                    if (state.has_soft_mask) {
                        QwPdfViewSoftMask soft_mask;
                        memset(&soft_mask, 0, sizeof(soft_mask));
                        if (interpreter->scope_depth > 0u &&
                            qw_pdf_view_soft_mask_in_scope(
                                interpreter->doc,
                                interpreter->scopes[interpreter->scope_depth -
                                                    1u],
                                interpreter->pending_name, &soft_mask) ==
                                QW_STATUS_OK) {
                            op = qw_pdf_emit(
                                interpreter, QW_PDF_RENDER_OP_SOFT_MASK_BEGIN);
                            if (op != NULL) {
                                op->data.soft_mask.luminosity =
                                    soft_mask.luminosity;
                            }
                            interpreter->stack[interpreter->depth++] =
                                interpreter->state;
                            if (soft_mask.has_matrix) {
                                QwPdfRenderMatrix matrix;
                                matrix.a = soft_mask.matrix[0];
                                matrix.b = soft_mask.matrix[1];
                                matrix.c = soft_mask.matrix[2];
                                matrix.d = soft_mask.matrix[3];
                                matrix.e = soft_mask.matrix[4];
                                matrix.f = soft_mask.matrix[5];
                                interpreter->state.ctm = qw_pdf_multiply(
                                    matrix, interpreter->state.ctm);
                            }
                            {
                                int pushed = 0;
                                if (soft_mask.scope != NULL &&
                                    interpreter->scope_depth < 16u) {
                                    interpreter->scopes
                                        [interpreter->scope_depth++] =
                                        soft_mask.scope;
                                    pushed = 1;
                                }
                                qw_pdf_interpret_stream(
                                    interpreter, soft_mask.content,
                                    soft_mask.size);
                                if (soft_mask.scope != NULL) {
                                    if (pushed) {
                                        --interpreter->scope_depth;
                                    }
                                    qw_pdf_view_scope_free(soft_mask.scope);
                                }
                            }
                            if (interpreter->depth > 0) {
                                interpreter->state =
                                    interpreter->stack[--interpreter->depth];
                            }
                            qw_pdf_emit(interpreter,
                                        QW_PDF_RENDER_OP_SOFT_MASK_END);
                        }
                    }
                }
            }
        } else if (strcmp(token.text, "sh") == 0) {
            if (interpreter->has_pending_name && interpreter->doc != NULL &&
                interpreter->scope_depth > 0u) {
                QwPdfViewShading shading;
                QwStatus shading_status = qw_pdf_view_shading_in_scope(
                    interpreter->doc,
                    interpreter->scopes[interpreter->scope_depth - 1u],
                    interpreter->pending_name, &shading);
                if (shading_status == QW_STATUS_OK &&
                    (shading.type == 4 || shading.type == 5 ||
                     shading.type == 6 || shading.type == 7)) {
                    qw_pdf_emit_mesh(interpreter, interpreter->pending_name);
                } else if (shading_status == QW_STATUS_OK && shading.has_ramp) {
                    if (shading.type == 2) {
                        QwPdfRenderOp *op = qw_pdf_emit(
                            interpreter, QW_PDF_RENDER_OP_SHADING_AXIAL);
                        if (op != NULL) {
                            op->data.shading.x0 = shading.coords[0];
                            op->data.shading.y0 = shading.coords[1];
                            op->data.shading.x1 = shading.coords[2];
                            op->data.shading.y1 = shading.coords[3];
                            op->data.shading.r0 = shading.c0[0];
                            op->data.shading.g0 = shading.c0[1];
                            op->data.shading.b0 = shading.c0[2];
                            op->data.shading.r1 = shading.c1[0];
                            op->data.shading.g1 = shading.c1[1];
                            op->data.shading.b1 = shading.c1[2];
                            op->data.shading.exponent = shading.exponent;
                            op->data.shading.extend0 = shading.extend[0];
                            op->data.shading.extend1 = shading.extend[1];
                            op->data.shading.ramp_index = 0u;
                            (void)qw_pdf_emit_ramp(
                                interpreter, &shading,
                                &op->data.shading.ramp_index);
                        }
                    } else if (shading.type == 3) {
                        QwPdfRenderOp *op = qw_pdf_emit(
                            interpreter, QW_PDF_RENDER_OP_SHADING_RADIAL);
                        if (op != NULL) {
                            op->data.shading_radial.x0 = shading.coords[0];
                            op->data.shading_radial.y0 = shading.coords[1];
                            op->data.shading_radial.radius0 = shading.coords[2];
                            op->data.shading_radial.x1 = shading.coords[3];
                            op->data.shading_radial.y1 = shading.coords[4];
                            op->data.shading_radial.radius1 = shading.coords[5];
                            op->data.shading_radial.r0 = shading.c0[0];
                            op->data.shading_radial.g0 = shading.c0[1];
                            op->data.shading_radial.b0 = shading.c0[2];
                            op->data.shading_radial.r1 = shading.c1[0];
                            op->data.shading_radial.g1 = shading.c1[1];
                            op->data.shading_radial.b1 = shading.c1[2];
                            op->data.shading_radial.exponent = shading.exponent;
                            op->data.shading_radial.extend0 = shading.extend[0];
                            op->data.shading_radial.extend1 = shading.extend[1];
                            op->data.shading_radial.ramp_index = 0u;
                            (void)qw_pdf_emit_ramp(
                                interpreter, &shading,
                                &op->data.shading_radial.ramp_index);
                        }
                    }
                }
            }
        } else if (strcmp(token.text, "BI") == 0) {
            if (interpreter->inlines != NULL &&
                interpreter->inline_cursor < interpreter->inlines->count) {
                const QwPdfViewInlineImage *inline_image =
                    &interpreter->inlines->items[interpreter->inline_cursor];
                if (inline_image->image.data != NULL &&
                    inline_image->image.size > 0u &&
                    qw_pdf_ensure_image_capacity(interpreter)) {
                    QwPdfRenderImageEntry *entry =
                        &interpreter->images[interpreter->image_count];
                    QwPdfRenderOp *op;
                    memset(entry, 0, sizeof(*entry));
                    entry->data = (const uint8_t *)malloc(
                        inline_image->image.size);
                    if (entry->data != NULL) {
                        memcpy((void *)entry->data, inline_image->image.data,
                               inline_image->image.size);
                        entry->size = inline_image->image.size;
                        entry->media_type = qw_pdf_render_strdup(
                            inline_image->image.media_type);
                        entry->width = inline_image->image.width;
                        entry->height = inline_image->image.height;
                        entry->bits_per_component =
                            inline_image->image.bits_per_component;
                        entry->color_components =
                            inline_image->image.color_components;
                        op = qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_IMAGE);
                        if (op != NULL && entry->media_type != NULL) {
                            op->data.image.x = 0.0;
                            op->data.image.y = 0.0;
                            op->data.image.width = 1.0;
                            op->data.image.height = 1.0;
                            op->data.image.image_index =
                                (uint32_t)interpreter->image_count;
                            ++interpreter->image_count;
                        } else {
                            free((void *)entry->data);
                            free((void *)entry->media_type);
                        }
                    }
                }
                if (inline_image->end_offset <= lexer.size &&
                    inline_image->end_offset > lexer.pos) {
                    lexer.pos = inline_image->end_offset;
                } else {
                    interpreter->stop = 1;
                }
                ++interpreter->inline_cursor;
            } else {
                interpreter->stop = 1;
            }
        } else if (strcmp(token.text, "Do") == 0) {
            if (interpreter->has_pending_name) {
                qw_pdf_emit_image(interpreter, interpreter->pending_name);
                qw_pdf_emit_form(interpreter, interpreter->pending_name);
            }
        } else if (strcmp(token.text, "m") == 0) {
            double x, y;
            if (qw_pdf_operand(interpreter, 0u, &y) &&
                qw_pdf_operand(interpreter, 1u, &x)) {
                QwPdfRenderOp *op =
                    qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_MOVE_TO);
                if (op != NULL) {
                    op->data.point.x = x;
                    op->data.point.y = y;
                }
                interpreter->current_x = x;
                interpreter->current_y = y;
                interpreter->path_open = 1;
            }
        } else if (strcmp(token.text, "l") == 0) {
            double x, y;
            if (qw_pdf_operand(interpreter, 0u, &y) &&
                qw_pdf_operand(interpreter, 1u, &x)) {
                QwPdfRenderOp *op =
                    qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_LINE_TO);
                if (op != NULL) {
                    op->data.point.x = x;
                    op->data.point.y = y;
                }
                interpreter->current_x = x;
                interpreter->current_y = y;
                interpreter->path_open = 1;
            }
        } else if (strcmp(token.text, "c") == 0) {
            double x1, y1, x2, y2, x3, y3;
            if (qw_pdf_operand(interpreter, 0u, &y3) &&
                qw_pdf_operand(interpreter, 1u, &x3) &&
                qw_pdf_operand(interpreter, 2u, &y2) &&
                qw_pdf_operand(interpreter, 3u, &x2) &&
                qw_pdf_operand(interpreter, 4u, &y1) &&
                qw_pdf_operand(interpreter, 5u, &x1)) {
                QwPdfRenderOp *op =
                    qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CURVE_TO);
                if (op != NULL) {
                    op->data.curve.x1 = x1;
                    op->data.curve.y1 = y1;
                    op->data.curve.x2 = x2;
                    op->data.curve.y2 = y2;
                    op->data.curve.x3 = x3;
                    op->data.curve.y3 = y3;
                }
                interpreter->current_x = x3;
                interpreter->current_y = y3;
                interpreter->path_open = 1;
            }
        } else if (strcmp(token.text, "v") == 0) {
            double x2, y2, x3, y3;
            if (qw_pdf_operand(interpreter, 0u, &y3) &&
                qw_pdf_operand(interpreter, 1u, &x3) &&
                qw_pdf_operand(interpreter, 2u, &y2) &&
                qw_pdf_operand(interpreter, 3u, &x2)) {
                QwPdfRenderOp *op =
                    qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CURVE_TO);
                if (op != NULL) {
                    op->data.curve.x1 = interpreter->current_x;
                    op->data.curve.y1 = interpreter->current_y;
                    op->data.curve.x2 = x2;
                    op->data.curve.y2 = y2;
                    op->data.curve.x3 = x3;
                    op->data.curve.y3 = y3;
                }
                interpreter->current_x = x3;
                interpreter->current_y = y3;
                interpreter->path_open = 1;
            }
        } else if (strcmp(token.text, "y") == 0) {
            double x1, y1, x3, y3;
            if (qw_pdf_operand(interpreter, 0u, &y3) &&
                qw_pdf_operand(interpreter, 1u, &x3) &&
                qw_pdf_operand(interpreter, 2u, &y1) &&
                qw_pdf_operand(interpreter, 3u, &x1)) {
                QwPdfRenderOp *op =
                    qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CURVE_TO);
                if (op != NULL) {
                    op->data.curve.x1 = x1;
                    op->data.curve.y1 = y1;
                    op->data.curve.x2 = x3;
                    op->data.curve.y2 = y3;
                    op->data.curve.x3 = x3;
                    op->data.curve.y3 = y3;
                }
                interpreter->current_x = x3;
                interpreter->current_y = y3;
                interpreter->path_open = 1;
            }
        } else if (strcmp(token.text, "re") == 0) {
            double x, y, width, height;
            if (qw_pdf_operand(interpreter, 0u, &height) &&
                qw_pdf_operand(interpreter, 1u, &width) &&
                qw_pdf_operand(interpreter, 2u, &y) &&
                qw_pdf_operand(interpreter, 3u, &x)) {
                QwPdfRenderOp *op =
                    qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_RECT);
                if (op != NULL) {
                    op->data.rect.x = x;
                    op->data.rect.y = y;
                    op->data.rect.width = width;
                    op->data.rect.height = height;
                }
                interpreter->current_x = x;
                interpreter->current_y = y;
                interpreter->path_open = 1;
            }
        } else if (strcmp(token.text, "h") == 0) {
            (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CLOSE_PATH);
            interpreter->path_open = 1;
        } else if (strcmp(token.text, "f") == 0 ||
                   strcmp(token.text, "F") == 0) {
            qw_pdf_emit_fill(interpreter, QW_PDF_FILL_RULE_NONZERO);
            qw_pdf_reset_path(interpreter);
        } else if (strcmp(token.text, "f*") == 0) {
            qw_pdf_emit_fill(interpreter, QW_PDF_FILL_RULE_EVEN_ODD);
            qw_pdf_reset_path(interpreter);
        } else if (strcmp(token.text, "S") == 0) {
            qw_pdf_emit_stroke(interpreter);
            qw_pdf_reset_path(interpreter);
        } else if (strcmp(token.text, "s") == 0) {
            (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CLOSE_PATH);
            qw_pdf_emit_stroke(interpreter);
            qw_pdf_reset_path(interpreter);
        } else if (strcmp(token.text, "B") == 0 ||
                   strcmp(token.text, "b") == 0) {
            if (token.text[0] == 'b') {
                (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CLOSE_PATH);
            }
            qw_pdf_emit_fill(interpreter, QW_PDF_FILL_RULE_NONZERO);
            qw_pdf_emit_stroke(interpreter);
            qw_pdf_reset_path(interpreter);
        } else if (strcmp(token.text, "B*") == 0 ||
                   strcmp(token.text, "b*") == 0) {
            if (token.text[0] == 'b') {
                (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CLOSE_PATH);
            }
            qw_pdf_emit_fill(interpreter, QW_PDF_FILL_RULE_EVEN_ODD);
            qw_pdf_emit_stroke(interpreter);
            qw_pdf_reset_path(interpreter);
        } else if (strcmp(token.text, "Tr") == 0) {
            double mode;
            if (qw_pdf_operand(interpreter, 0u, &mode)) {
                interpreter->text_render_mode = (int)mode;
            }
        } else if (strcmp(token.text, "W") == 0 ||
                   strcmp(token.text, "W*") == 0) {
            interpreter->pending_clip = 1;
            interpreter->pending_clip_rule =
                token.text[1] == '*' ? QW_PDF_FILL_RULE_EVEN_ODD
                                     : QW_PDF_FILL_RULE_NONZERO;
        } else if (strcmp(token.text, "n") == 0) {
            if (interpreter->pending_clip) {
                QwPdfRenderOp *clip =
                    qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_CLIP);
                if (clip != NULL) {
                    clip->data.paint.rule = interpreter->pending_clip_rule;
                }
            } else if (interpreter->path_open) {
                (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_END_PATH);
            }
            qw_pdf_reset_path(interpreter);
        } else if (strcmp(token.text, "BI") == 0) {
            /* Inline images start binary data; v1 stops here. */
            interpreter->stop = 1;
        }
        interpreter->operand_count = 0u;
        interpreter->has_pending_name = 0;
        interpreter->pending_length = 0u;
        interpreter->pending_name[0] = '\0';
        if (!interpreter->in_array) {
            interpreter->element_count = 0u;
        }
    }
}


static int qw_pdf_ensure_pattern_capacity(QwPdfInterpreter *interpreter) {
    if (interpreter->pattern_count < interpreter->pattern_capacity) {
        return 1;
    }
    {
        size_t next = interpreter->pattern_capacity == 0u
                          ? 4u
                          : interpreter->pattern_capacity * 2u;
        QwPdfRenderPattern *grown = (QwPdfRenderPattern *)realloc(
            interpreter->patterns, next * sizeof(QwPdfRenderPattern));
        if (grown == NULL) {
            interpreter->stop = 1;
            return 0;
        }
        interpreter->patterns = grown;
        interpreter->pattern_capacity = next;
        memset(&interpreter->patterns[interpreter->pattern_count], 0,
               (next - interpreter->pattern_count) * sizeof(QwPdfRenderPattern));
    }
    return 1;
}

static void qw_pdf_paint_color_to_rgb(const double *color,
                                      size_t components, double rgb[3]) {
    size_t i;
    if (color == NULL || components == 0u) {
        rgb[0] = 0.0;
        rgb[1] = 0.0;
        rgb[2] = 0.0;
        return;
    }
    if (components == 1u) {
        rgb[0] = color[0];
        rgb[1] = color[0];
        rgb[2] = color[0];
    } else if (components == 3u) {
        rgb[0] = color[0];
        rgb[1] = color[1];
        rgb[2] = color[2];
    } else {
        rgb[0] = (1.0 - color[0]) * (1.0 - color[3]);
        rgb[1] = (1.0 - color[1]) * (1.0 - color[3]);
        rgb[2] = (1.0 - color[2]) * (1.0 - color[3]);
    }
    for (i = 0u; i < 3u; ++i) {
        if (rgb[i] < 0.0) rgb[i] = 0.0;
        if (rgb[i] > 1.0) rgb[i] = 1.0;
    }
}

static void qw_pdf_emit_pattern(QwPdfInterpreter *interpreter,
                                const char *name, const double *color,
                                size_t color_components) {
    QwPdfViewPattern pattern;
    QwPdfRenderPattern *entry;
    QwPdfViewScope *pattern_scope = NULL;
    int saved_pattern;

    if (interpreter->doc == NULL || interpreter->scope_depth == 0u ||
        interpreter->pattern_depth >= 8u || name == NULL) {
        return;
    }
    if (qw_pdf_view_pattern_in_scope(
            interpreter->doc,
            interpreter->scopes[interpreter->scope_depth - 1u], name,
            &pattern) != QW_STATUS_OK) {
        return;
    }
    if (pattern.type != 1 ||
        (pattern.paint_type != 1 && pattern.paint_type != 2) ||
        pattern.content == NULL || pattern.content_size == 0u) {
        return;
    }
    if (!qw_pdf_ensure_pattern_capacity(interpreter)) {
        return;
    }
    entry = &interpreter->patterns[interpreter->pattern_count];
    memset(entry, 0, sizeof(*entry));
    entry->bbox[0] = pattern.bbox[0];
    entry->bbox[1] = pattern.bbox[1];
    entry->bbox[2] = pattern.bbox[2];
    entry->bbox[3] = pattern.bbox[3];
    entry->xstep = pattern.xstep;
    entry->ystep = pattern.ystep;
    entry->matrix.a = pattern.matrix.a;
    entry->matrix.b = pattern.matrix.b;
    entry->matrix.c = pattern.matrix.c;
    entry->matrix.d = pattern.matrix.d;
    entry->matrix.e = pattern.matrix.e;
    entry->matrix.f = pattern.matrix.f;
    entry->has_matrix = pattern.has_matrix;
    entry->paint_type = pattern.paint_type;
    entry->first_op = (uint32_t)interpreter->op_count;

    if (interpreter->scope_depth < 16u &&
        qw_pdf_view_scope_pattern(interpreter->doc, interpreter->page_index,
                                  interpreter->scopes[interpreter->scope_depth -
                                                      1u],
                                  name, &pattern_scope) == QW_STATUS_OK) {
        interpreter->scopes[interpreter->scope_depth++] = pattern_scope;
    }
    saved_pattern = interpreter->current_pattern;
    interpreter->current_pattern = -1;
    ++interpreter->pattern_depth;
    {
        QwPdfRenderMatrix identity = qw_pdf_identity();
        if (interpreter->depth < QW_PDF_MAX_DEPTH) {
            interpreter->stack[interpreter->depth++] = interpreter->state;
            interpreter->state.ctm = identity;
            if (pattern.paint_type == 2) {
                double rgb[3];
                QwPdfRenderOp *color_op;
                qw_pdf_paint_color_to_rgb(color, color_components, rgb);
                interpreter->state.fill[0] = rgb[0];
                interpreter->state.fill[1] = rgb[1];
                interpreter->state.fill[2] = rgb[2];
                color_op = qw_pdf_emit(interpreter,
                                       QW_PDF_RENDER_OP_SET_FILL_COLOR);
                if (color_op != NULL) {
                    color_op->data.color.r = rgb[0];
                    color_op->data.color.g = rgb[1];
                    color_op->data.color.b = rgb[2];
                }
            }
            qw_pdf_interpret_stream(interpreter, pattern.content,
                                    pattern.content_size);
            interpreter->state = interpreter->stack[--interpreter->depth];
        }
    }
    --interpreter->pattern_depth;
    interpreter->current_pattern = saved_pattern;
    if (pattern_scope != NULL) {
        --interpreter->scope_depth;
        qw_pdf_view_scope_free(pattern_scope);
    }
    entry->op_count = (uint32_t)(interpreter->op_count - entry->first_op);
    interpreter->current_pattern = (int)interpreter->pattern_count;
    ++interpreter->pattern_count;
}

static int qw_pdf_interpret(QwPdfInterpreter *interpreter,
                            const uint8_t *data, size_t size) {
    interpreter->state.fill[0] = 0.0;
    interpreter->state.fill[1] = 0.0;
    interpreter->state.fill[2] = 0.0;
    memcpy(interpreter->state.stroke, interpreter->state.fill,
           sizeof(interpreter->state.stroke));
    interpreter->state.line_width = 1.0;
    qw_pdf_interpret_stream(interpreter, data, size);
    return interpreter->stop ? 0 : 1;
}


static void qw_pdf_emit_annotations(QwPdfInterpreter *interpreter,
                                    QwPdfViewDoc *doc, size_t index) {
    QwPdfViewPageAnnotations annotations;
    size_t i;

    memset(&annotations, 0, sizeof(annotations));
    if (qw_pdf_view_page_annotations(doc, index, &annotations) !=
        QW_STATUS_OK) {
        return;
    }
    for (i = 0u; i < annotations.count; ++i) {
        const QwPdfViewAnnotation *annotation = &annotations.items[i];
        QwPdfRenderMatrix placement;
        double sx = 1.0;
        double sy = 1.0;
        double tx;
        double ty;

        if (!annotation->visible || !annotation->has_appearance ||
            annotation->appearance == NULL) {
            continue;
        }
        if (interpreter->depth >= QW_PDF_MAX_DEPTH ||
            interpreter->form_depth >= 16u) {
            continue;
        }
        if (annotation->appearance_bbox.x1 > annotation->appearance_bbox.x0 &&
            annotation->appearance_bbox.y1 > annotation->appearance_bbox.y0 &&
            annotation->rect.x1 > annotation->rect.x0 &&
            annotation->rect.y1 > annotation->rect.y0) {
            sx = (annotation->rect.x1 - annotation->rect.x0) /
                 (annotation->appearance_bbox.x1 -
                  annotation->appearance_bbox.x0);
            sy = (annotation->rect.y1 - annotation->rect.y0) /
                 (annotation->appearance_bbox.y1 -
                  annotation->appearance_bbox.y0);
        }
        tx = annotation->rect.x0 - annotation->appearance_bbox.x0 * sx;
        ty = annotation->rect.y0 - annotation->appearance_bbox.y0 * sy;
        placement = qw_pdf_translate(tx, ty);
        placement.a = sx;
        placement.d = sy;

        (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_SAVE);
        interpreter->stack[interpreter->depth++] = interpreter->state;
        interpreter->state.ctm = qw_pdf_multiply(placement,
                                                 interpreter->state.ctm);
        if (annotation->has_matrix) {
            QwPdfRenderMatrix matrix;
            matrix.a = annotation->matrix.a;
            matrix.b = annotation->matrix.b;
            matrix.c = annotation->matrix.c;
            matrix.d = annotation->matrix.d;
            matrix.e = annotation->matrix.e;
            matrix.f = annotation->matrix.f;
            interpreter->state.ctm =
                qw_pdf_multiply(matrix, interpreter->state.ctm);
        }
        ++interpreter->form_depth;
        {
            QwPdfViewScope *child = NULL;
            const QwPdfViewScope *parent =
                interpreter->scope_depth > 0u
                    ? interpreter->scopes[interpreter->scope_depth - 1u]
                    : NULL;
            int pushed = 0;
            if (interpreter->scope_depth < 16u &&
                qw_pdf_view_scope_annotation(interpreter->doc, index, parent,
                                             i, &child) == QW_STATUS_OK) {
                interpreter->scopes[interpreter->scope_depth++] = child;
                pushed = 1;
            }
            qw_pdf_emit_bbox_clip(interpreter, &annotation->appearance_bbox);
            qw_pdf_interpret_stream(interpreter, annotation->appearance,
                                    annotation->appearance_size);
            if (pushed) {
                --interpreter->scope_depth;
                qw_pdf_view_scope_free(child);
            }
        }
        --interpreter->form_depth;
        (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_RESTORE);
        interpreter->state = interpreter->stack[--interpreter->depth];
    }
    qw_pdf_view_page_annotations_free(&annotations);
}

QwStatus qw_pdf_render_page(QwPdfViewDoc *doc, size_t index,
                            QwPdfDisplayList *out_list) {
    const uint8_t *content = NULL;
    size_t content_size = 0u;
    QwPdfInterpreter interpreter;
    QwPdfViewPageImages page_images;
    QwPdfViewPageForms forms;
    QwPdfViewPageInlineImages inlines;
    QwPdfViewScope *page_scope = NULL;
    QwStatus status;

    if (doc == NULL || out_list == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_list, 0, sizeof(*out_list));
    status = qw_pdf_view_page_content(doc, index, &content, &content_size);
    if (status != QW_STATUS_OK) {
        return status;
    }
    out_list->struct_size = sizeof(*out_list);
    out_list->version = QW_PDF_DISPLAY_LIST_VERSION;
    out_list->page_index = index;
    if (content == NULL || content_size == 0u) {
        return QW_STATUS_OK;
    }
    memset(&interpreter, 0, sizeof(interpreter));
    memset(&page_images, 0, sizeof(page_images));
    memset(&forms, 0, sizeof(forms));
    memset(&inlines, 0, sizeof(inlines));
    status = qw_pdf_view_page_images(doc, index, &page_images);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pdf_view_page_forms(doc, index, &forms);
    if (status != QW_STATUS_OK) {
        qw_pdf_view_page_images_free(&page_images);
        return status;
    }
    status = qw_pdf_view_scope_page(doc, index, &page_scope);
    if (status != QW_STATUS_OK) {
        qw_pdf_view_page_images_free(&page_images);
        qw_pdf_view_page_forms_free(&forms);
        return status;
    }
    status = qw_pdf_view_page_inline_images(doc, index, &inlines);
    if (status != QW_STATUS_OK) {
        qw_pdf_view_page_images_free(&page_images);
        qw_pdf_view_page_forms_free(&forms);
        return status;
    }
    interpreter.page_images = &page_images;
    interpreter.forms = &forms;
    interpreter.inlines = &inlines;
    interpreter.scopes[0] = page_scope;
    interpreter.scope_depth = 1u;
    interpreter.doc = doc;
    interpreter.page_index = index;
    {
        QwPdfViewPageInfo info;
        memset(&info, 0, sizeof(info));
        interpreter.state.ctm = qw_pdf_identity();
        if (qw_pdf_view_page_info(doc, index, &info) == QW_STATUS_OK) {
            if (info.rotation == 90) {
                interpreter.state.ctm.a = 0.0;
                interpreter.state.ctm.b = -1.0;
                interpreter.state.ctm.c = 1.0;
                interpreter.state.ctm.d = 0.0;
                interpreter.state.ctm.e = -info.crop_box.y0;
                interpreter.state.ctm.f = info.crop_box.x1;
            } else if (info.rotation == 180) {
                interpreter.state.ctm.a = -1.0;
                interpreter.state.ctm.b = 0.0;
                interpreter.state.ctm.c = 0.0;
                interpreter.state.ctm.d = -1.0;
                interpreter.state.ctm.e = info.crop_box.x1;
                interpreter.state.ctm.f = info.crop_box.y1;
            } else if (info.rotation == 270) {
                interpreter.state.ctm.a = 0.0;
                interpreter.state.ctm.b = 1.0;
                interpreter.state.ctm.c = -1.0;
                interpreter.state.ctm.d = 0.0;
                interpreter.state.ctm.e = info.crop_box.y1;
                interpreter.state.ctm.f = -info.crop_box.x0;
            }
        }
    }
    qw_pdf_interpret(&interpreter, content, content_size);
    qw_pdf_emit_annotations(&interpreter, doc, index);
    out_list->ops = interpreter.ops;
    out_list->op_count = interpreter.op_count;
    out_list->strings = interpreter.strings;
    out_list->strings_size = interpreter.strings_size;
    out_list->texts = interpreter.texts;
    out_list->text_count = interpreter.text_count;
    out_list->fonts = interpreter.fonts;
    out_list->font_count = interpreter.font_count;
    out_list->glyphs = interpreter.glyphs;
    out_list->glyph_count = interpreter.glyph_count;
    out_list->images = interpreter.images;
    out_list->image_count = interpreter.image_count;
    out_list->patterns = interpreter.patterns;
    out_list->pattern_count = interpreter.pattern_count;
    out_list->stops = interpreter.stops;
    out_list->stop_count = interpreter.stop_count;
    out_list->ramps = interpreter.ramps;
    out_list->ramp_count = interpreter.ramp_count;
    out_list->mesh_vertices = interpreter.mesh_vertices;
    out_list->mesh_vertex_count = interpreter.mesh_vertex_count;
    out_list->mesh_triangles = interpreter.mesh_triangles;
    out_list->mesh_triangle_count = interpreter.mesh_triangle_count;
    qw_pdf_view_page_images_free(&page_images);
    qw_pdf_view_page_forms_free(&forms);
    qw_pdf_view_page_inline_images_free(&inlines);
    qw_pdf_view_scope_free(page_scope);
    if (interpreter.op_count >= QW_PDF_MAX_OPS) {
        qw_pdf_display_list_free(out_list);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    return QW_STATUS_OK;
}

void qw_pdf_display_list_free(QwPdfDisplayList *list) {
    size_t i;

    if (list == NULL) {
        return;
    }
    for (i = 0u; i < list->font_count; ++i) {
        free(list->fonts[i].data);
    }
    free(list->fonts);
    free(list->glyphs);
    for (i = 0u; i < list->image_count; ++i) {
        free((void *)list->images[i].data);
        free((void *)list->images[i].media_type);
        free((void *)list->images[i].mask);
    }
    free(list->images);
    free(list->patterns);
    free(list->stops);
    free(list->ramps);
    free(list->mesh_vertices);
    free(list->mesh_triangles);
    free(list->texts);
    free(list->strings);
    free(list->ops);
    memset(list, 0, sizeof(*list));
}

uint32_t qw_pdf_render_abi_version(void) {
    return QUIREWISE_PDF_RENDER_ABI_VERSION;
}
