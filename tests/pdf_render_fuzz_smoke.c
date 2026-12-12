/*
 * Deterministic mutation smoke test for the display-list renderer: mutate a
 * valid fixture, open it through the view handle, interpret a few pages into
 * display lists, and release everything. The test asserts only that the
 * library returns, hands out self-consistent lists, and never crashes.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf_render/pdf_render.h"

#define FUZZ_SEED UINT32_C(0x85ebca6b)
#define FUZZ_RUNS 60u
#define FUZZ_SEEDS 3u

static uint32_t rng_state = FUZZ_SEED;

static uint32_t next_random(void) {
    uint32_t value = rng_state;
    value ^= value << 13u;
    value ^= value >> 17u;
    value ^= value << 5u;
    rng_state = value;
    return value;
}

static unsigned char *read_file(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    unsigned char *data;
    long length;
    if (file == NULL) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return NULL; }
    length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return NULL; }
    data = (unsigned char *)malloc((size_t)length);
    if (data == NULL) { fclose(file); return NULL; }
    if (fread(data, 1u, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *out_size = (size_t)length;
    return data;
}

static size_t mutate(const unsigned char *seed, size_t seed_size,
                     unsigned char *buffer, size_t capacity) {
    size_t length = seed_size > capacity ? capacity : seed_size;
    unsigned int flips = 1u + next_random() % 4u;
    size_t index;
    memcpy(buffer, seed, length);
    if (next_random() % 8u == 0u && length > 1u) {
        length = 1u + next_random() % length;
    }
    for (index = 0u; index < flips && length > 0u; ++index) {
        size_t position = next_random() % length;
        buffer[position] = (unsigned char)(buffer[position] ^
                                           (unsigned char)(1u << (next_random() % 8u)));
    }
    return length;
}

static void exercise_page(QwPdfViewDoc *doc, size_t index) {
    QwPdfDisplayList list;
    memset(&list, 0, sizeof(list));
    if (qw_pdf_render_page(doc, index, &list) == QW_STATUS_OK) {
        size_t op;
        for (op = 0u; op < list.op_count; ++op) {
            if (list.ops[op].size != sizeof(QwPdfRenderOp)) {
                fprintf(stderr, "pdf_render_fuzz: unstable op record size\n");
                break;
            }
        }
        qw_pdf_display_list_free(&list);
    }
}

static void exercise(const unsigned char *seed, size_t seed_size,
                     const char *label) {
    unsigned char *buffer = (unsigned char *)malloc(seed_size + 64u);
    size_t ok = 0u;
    size_t rejected = 0u;
    size_t run;
    if (buffer == NULL) return;
    for (run = 0u; run < FUZZ_RUNS; ++run) {
        QwPdfViewDoc *doc = NULL;
        size_t size = mutate(seed, seed_size, buffer, seed_size + 64u);
        if (qw_pdf_view_open_memory(buffer, size, NULL, &doc, NULL) ==
            QW_STATUS_OK) {
            size_t pages = qw_pdf_view_page_count(doc);
            size_t page;
            ++ok;
            for (page = 0u; page < pages && page < 3u; ++page) {
                exercise_page(doc, page);
            }
            qw_pdf_view_close(doc);
        } else {
            ++rejected;
        }
    }
    free(buffer);
    printf("%s: %zu opened, %zu rejected\n", label, ok, rejected);
}

int main(void) {
    const char *dir = getenv("QW_PDF_RENDER_DATA_DIR");
    const char *names[FUZZ_SEEDS] = {"text-lines.pdf", "annot-square.pdf",
                                     "form-text.pdf"};
    char path[1024];
    size_t i;
    int opened = 0;
    if (dir == NULL) {
        dir = ".";
    }
    for (i = 0u; i < FUZZ_SEEDS; ++i) {
        size_t size = 0u;
        unsigned char *seed;
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        seed = read_file(path, &size);
        if (seed == NULL) {
            fprintf(stderr, "pdf_render_fuzz: cannot read %s\n", path);
            return 1;
        }
        exercise(seed, size, names[i]);
        free(seed);
        ++opened;
    }
    printf("pdf_render_fuzz: %d seeds, %u runs each\n", opened, FUZZ_RUNS);
    return 0;
}
