/*
 * Content stream interpreter (v1): paths, graphics state and colours.
 *
 * Tokenising is intentionally small and local: the parser in quirewise-pdf owns
 * the object model, this file only walks the decoded page content bytes.
 */

#include "quirewise/pdf_render/pdf_render.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define QW_PDF_MAX_OPS ((size_t)1000000u)
#define QW_PDF_MAX_OPERANDS 64u
#define QW_PDF_MAX_DEPTH 64u

typedef enum QwPdfTokKind {
    QW_PDF_TOK_EOF = 0,
    QW_PDF_TOK_NUMBER = 1,
    QW_PDF_TOK_OP = 2,
    QW_PDF_TOK_OTHER = 3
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
} QwPdfInterpreter;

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

static void qw_pdf_lexer_string(QwPdfLexer *lexer) {
    int depth = 0;

    while (lexer->pos < lexer->size) {
        uint8_t c = lexer->data[lexer->pos++];
        if (c == '\\') {
            if (lexer->pos < lexer->size) {
                ++lexer->pos;
            }
            continue;
        }
        if (c == '(') {
            ++depth;
        } else if (c == ')') {
            --depth;
            if (depth <= 0) {
                return;
            }
        }
    }
}

static void qw_pdf_lexer_hex(QwPdfLexer *lexer) {
    while (lexer->pos < lexer->size && lexer->data[lexer->pos] != '>') {
        ++lexer->pos;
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
        qw_pdf_lexer_string(lexer);
        token->kind = QW_PDF_TOK_OTHER;
        return 1;
    }
    if (c == '<') {
        if (lexer->pos + 1u < lexer->size &&
            lexer->data[lexer->pos + 1u] == '<') {
            lexer->pos += 2u;
        } else {
            ++lexer->pos;
            qw_pdf_lexer_hex(lexer);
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
        token->kind = QW_PDF_TOK_OTHER;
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
    }
}

static void qw_pdf_emit_stroke(QwPdfInterpreter *interpreter) {
    qw_pdf_paint_begin(interpreter);
    (void)qw_pdf_emit(interpreter, QW_PDF_RENDER_OP_STROKE);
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

static int qw_pdf_interpret(QwPdfInterpreter *interpreter,
                            const uint8_t *data, size_t size) {
    QwPdfLexer lexer;
    QwPdfToken token;

    lexer.data = data;
    lexer.size = size;
    lexer.pos = 0u;
    interpreter->state.ctm = qw_pdf_identity();
    interpreter->state.fill[0] = 0.0;
    interpreter->state.fill[1] = 0.0;
    interpreter->state.fill[2] = 0.0;
    memcpy(interpreter->state.stroke, interpreter->state.fill,
           sizeof(interpreter->state.stroke));
    interpreter->state.line_width = 1.0;

    while (!interpreter->stop && qw_pdf_lexer_next(&lexer, &token)) {
        if (token.kind == QW_PDF_TOK_NUMBER) {
            if (interpreter->operand_count < QW_PDF_MAX_OPERANDS) {
                interpreter->operands[interpreter->operand_count++] =
                    token.number;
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
                qw_pdf_set_color(interpreter, token.text[0] == 'R', r, g, b);
            }
        } else if (strcmp(token.text, "G") == 0 || strcmp(token.text, "g") == 0) {
            double v;
            if (qw_pdf_operand(interpreter, 0u, &v)) {
                qw_pdf_set_color(interpreter, token.text[0] == 'G', v, v, v);
            }
        } else if (strcmp(token.text, "K") == 0 || strcmp(token.text, "k") == 0) {
            double c, m, y, k, r, g, b;
            if (qw_pdf_operand(interpreter, 0u, &k) &&
                qw_pdf_operand(interpreter, 1u, &y) &&
                qw_pdf_operand(interpreter, 2u, &m) &&
                qw_pdf_operand(interpreter, 3u, &c)) {
                qw_pdf_cmyk(c, m, y, k, &r, &g, &b);
                qw_pdf_set_color(interpreter, token.text[0] == 'K', r, g, b);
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
    }
    return interpreter->stop ? 0 : 1;
}

QwStatus qw_pdf_render_page(QwPdfViewDoc *doc, size_t index,
                            QwPdfDisplayList *out_list) {
    const uint8_t *content = NULL;
    size_t content_size = 0u;
    QwPdfInterpreter interpreter;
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
    qw_pdf_interpret(&interpreter, content, content_size);
    out_list->ops = interpreter.ops;
    out_list->op_count = interpreter.op_count;
    if (interpreter.op_count >= QW_PDF_MAX_OPS) {
        qw_pdf_display_list_free(out_list);
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    {
        QwPdfViewPageText snapshot;
        size_t text_count = 0u;
        size_t image_count = 0u;
        size_t i;
        size_t string_bytes = 0u;
        size_t total;
        char *strings = NULL;
        QwPdfRenderTextEntry *texts = NULL;
        QwPdfRenderImageEntry *images = NULL;
        size_t text_index = 0u;
        size_t image_index = 0u;
        size_t string_at = 0u;

        memset(&snapshot, 0, sizeof(snapshot));
        status = qw_pdf_view_page_text(doc, index, &snapshot);
        if (status != QW_STATUS_OK) {
            qw_pdf_display_list_free(out_list);
            return status;
        }
        for (i = 0u; i < snapshot.run_count; ++i) {
            const QwPdfViewRun *run = &snapshot.runs[i];
            if (run->is_image) {
                if (run->image_data != NULL) {
                    ++image_count;
                }
            } else if (run->text != NULL && run->text[0] != '\0') {
                ++text_count;
                string_bytes += strlen(run->text);
                if (run->font_name != NULL) {
                    string_bytes += strlen(run->font_name);
                }
            }
        }
        total = out_list->op_count + text_count + image_count;
        if (total > QW_PDF_MAX_OPS) {
            qw_pdf_view_page_text_free(&snapshot);
            qw_pdf_display_list_free(out_list);
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        if (total > out_list->op_count) {
            QwPdfRenderOp *ops = (QwPdfRenderOp *)realloc(
                out_list->ops, total * sizeof(QwPdfRenderOp));
            if (ops == NULL) {
                qw_pdf_view_page_text_free(&snapshot);
                qw_pdf_display_list_free(out_list);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            out_list->ops = ops;
        }
        if (text_count > 0u) {
            texts = (QwPdfRenderTextEntry *)calloc(
                text_count, sizeof(QwPdfRenderTextEntry));
            strings = (char *)malloc(string_bytes == 0u ? 1u : string_bytes);
            if (texts == NULL || strings == NULL) {
                free(texts);
                free(strings);
                qw_pdf_view_page_text_free(&snapshot);
                qw_pdf_display_list_free(out_list);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        if (image_count > 0u) {
            images = (QwPdfRenderImageEntry *)calloc(
                image_count, sizeof(QwPdfRenderImageEntry));
            if (images == NULL) {
                free(texts);
                free(strings);
                qw_pdf_view_page_text_free(&snapshot);
                qw_pdf_display_list_free(out_list);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        for (i = 0u; i < snapshot.run_count; ++i) {
            const QwPdfViewRun *run = &snapshot.runs[i];
            QwPdfRenderOp *op = &out_list->ops[out_list->op_count];
            memset(op, 0, sizeof(*op));
            op->size = (uint32_t)sizeof(QwPdfRenderOp);
            op->ctm = qw_pdf_identity();
            if (run->is_image) {
                QwPdfRenderImageEntry *entry;
                if (run->image_data == NULL) {
                    continue;
                }
                entry = &images[image_index];
                entry->data = (const uint8_t *)malloc(run->image_size);
                if (entry->data == NULL) {
                    free(texts);
                    free(strings);
                    qw_pdf_view_page_text_free(&snapshot);
                    qw_pdf_display_list_free(out_list);
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                memcpy((void *)entry->data, run->image_data, run->image_size);
                entry->size = run->image_size;
                entry->media_type = run->image_media_type != NULL
                                        ? qw_pdf_render_strdup(run->image_media_type)
                                        : NULL;
                entry->width = run->image_width;
                entry->height = run->image_height;
                op->kind = QW_PDF_RENDER_OP_IMAGE;
                op->data.image.x = run->bbox.x0;
                op->data.image.y = run->bbox.y0;
                op->data.image.width = run->bbox.x1 - run->bbox.x0;
                op->data.image.height = run->bbox.y1 - run->bbox.y0;
                op->data.image.image_index = (uint32_t)image_index;
                ++image_index;
                ++out_list->op_count;
            } else if (run->text != NULL && run->text[0] != '\0') {
                QwPdfRenderTextEntry *entry = &texts[text_index];
                size_t length = strlen(run->text);
                uint32_t font_offset = 0u;
                uint32_t font_length = 0u;
                entry->offset = (uint32_t)string_at;
                entry->length = (uint32_t)length;
                memcpy(strings + string_at, run->text, length);
                string_at += length;
                if (run->font_name != NULL) {
                    size_t font_length_size = strlen(run->font_name);
                    font_offset = (uint32_t)string_at;
                    font_length = (uint32_t)font_length_size;
                    memcpy(strings + string_at, run->font_name,
                           font_length_size);
                    string_at += font_length_size;
                }
                entry->font_offset = font_offset;
                entry->font_length = font_length;
                op->kind = QW_PDF_RENDER_OP_TEXT;
                op->data.text.x = run->bbox.x0;
                op->data.text.y = run->bbox.y0;
                op->data.text.size = run->font_size > 0.0 ? run->font_size : 10.0;
                op->data.text.color = run->color;
                op->data.text.text_index = (uint32_t)text_index;
                ++text_index;
                ++out_list->op_count;
            }
        }
        out_list->version = QW_PDF_DISPLAY_LIST_VERSION;
        out_list->strings = strings;
        out_list->strings_size = string_bytes;
        out_list->texts = texts;
        out_list->text_count = text_count;
        out_list->images = images;
        out_list->image_count = image_count;
        qw_pdf_view_page_text_free(&snapshot);
    }
    return QW_STATUS_OK;
}

void qw_pdf_display_list_free(QwPdfDisplayList *list) {
    size_t i;

    if (list == NULL) {
        return;
    }
    for (i = 0u; i < list->image_count; ++i) {
        free((void *)list->images[i].data);
        free((void *)list->images[i].media_type);
    }
    free(list->images);
    free(list->texts);
    free(list->strings);
    free(list->ops);
    memset(list, 0, sizeof(*list));
}

uint32_t qw_pdf_render_abi_version(void) {
    return QUIREWISE_PDF_RENDER_ABI_VERSION;
}
