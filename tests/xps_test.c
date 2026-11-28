#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/xps/xps.h"

#ifndef QW_XPS_TEXT_FIXTURE
#  define QW_XPS_TEXT_FIXTURE "sample.xps"
#endif
#ifndef QW_XPS_IMAGE_FIXTURE
#  define QW_XPS_IMAGE_FIXTURE "image.xps"
#endif

static int fail(const char *message) {
    fprintf(stderr, "xps_test: %s\n", message);
    return 1;
}

static int read_xps(const char *path, QwDocument **out_document,
                    QwReport *report) {
    QwReadOptions options;
    QwSource source;
    QwError error;
    int status;
    qw_read_options_init(&options);
    options.format_hint = "xps";
    options.source_path = path;
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_read(&source, &options, out_document, report);
    qw_source_close(&source);
    return status;
}

static int fixed_has_text(const QwDocument *document, const char *needle) {
    const QwFixedView *fixed = qw_document_fixed(document);
    size_t page_index;
    size_t block_index;
    size_t run_index;
    if (fixed == NULL) {
        return 0;
    }
    for (page_index = 0; page_index < fixed->page_count; page_index++) {
        const QwFixedPage *page = &fixed->pages[page_index];
        for (block_index = 0; block_index < page->block_count; block_index++) {
            const QwFixedBlock *block = &page->blocks[block_index];
            for (run_index = 0; run_index < block->text_run_count; run_index++) {
                if (block->text_runs[run_index].text != NULL &&
                    strstr(block->text_runs[run_index].text, needle) != NULL) {
                    return 1;
                }
            }
        }
    }
    return 0;
}

static int fixed_has_image(const QwDocument *document) {
    const QwFixedView *fixed = qw_document_fixed(document);
    size_t page_index;
    size_t block_index;
    if (fixed == NULL) {
        return 0;
    }
    for (page_index = 0; page_index < fixed->page_count; page_index++) {
        const QwFixedPage *page = &fixed->pages[page_index];
        for (block_index = 0; block_index < page->block_count; block_index++) {
            const QwFixedBlock *block = &page->blocks[block_index];
            if (block->kind == QW_FIXED_IMAGE && block->image.data != NULL &&
                block->image.size > 0u) {
                return 1;
            }
        }
    }
    return 0;
}

int main(void) {
    QwError error;
    QwReport *report = NULL;
    QwDocument *document = NULL;
    int status;

    qw_error_clear(&error);
    status = quirewise_xps_register(&error);
    if (status != QW_STATUS_OK) {
        return fail("registration failed");
    }
    report = qw_report_create();
    if (report == NULL) {
        return fail("report allocation failed");
    }
    status = read_xps(QW_XPS_TEXT_FIXTURE, &document, report);
    if (status != QW_STATUS_OK || document == NULL ||
        !fixed_has_text(document, "XPS page text")) {
        qw_document_free(document);
        qw_report_destroy(report);
        return fail("XPS text page read failed");
    }
    qw_document_free(document);
    document = NULL;
    status = read_xps(QW_XPS_IMAGE_FIXTURE, &document, report);
    if (status != QW_STATUS_OK || document == NULL ||
        !fixed_has_text(document, "XPS image page") ||
        !fixed_has_image(document)) {
        qw_document_free(document);
        qw_report_destroy(report);
        return fail("XPS image page read failed");
    }
    qw_document_free(document);
    qw_report_destroy(report);
    puts("xps_test: ok");
    return 0;
}
