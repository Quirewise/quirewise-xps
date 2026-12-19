#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/core/xml.h"
#include "quirewise/core/zip.h"
#include "quirewise/xps/xps.h"

static const char *const qw_xps_formats[] = {"xps"};
static const QwExtension qw_xps_extensions[] = {{".xps", "xps"}};

static const char *qw_xps_basename(const char *path) {
    const char *slash;
    const char *backslash;
    const char *base;
    if (path == NULL) {
        return "xps";
    }
    slash = strrchr(path, '/');
    backslash = strrchr(path, '\\');
    base = path;
    if (slash != NULL && slash + 1 > base) {
        base = slash + 1;
    }
    if (backslash != NULL && backslash + 1 > base) {
        base = backslash + 1;
    }
    return base[0] != '\0' ? base : "xps";
}

static int qw_xps_ends_with(const char *name, const char *suffix) {
    size_t name_length;
    size_t suffix_length;
    if (name == NULL || suffix == NULL) {
        return 0;
    }
    name_length = strlen(name);
    suffix_length = strlen(suffix);
    if (name_length < suffix_length) {
        return 0;
    }
    return strcmp(name + name_length - suffix_length, suffix) == 0;
}

static const char *qw_xps_media_type(const char *name) {
    if (qw_xps_ends_with(name, ".png")) {
        return "image/png";
    }
    if (qw_xps_ends_with(name, ".jpg") || qw_xps_ends_with(name, ".jpeg")) {
        return "image/jpeg";
    }
    if (qw_xps_ends_with(name, ".tif") || qw_xps_ends_with(name, ".tiff")) {
        return "image/tiff";
    }
    if (qw_xps_ends_with(name, ".wdp")) {
        return "image/vnd.ms-photo";
    }
    return "application/octet-stream";
}

static double qw_xps_number(const QwXmlNode *node, const char *name,
                            double fallback) {
    const char *value = qw_xml_attr_any(node, name);
    if (value == NULL) {
        return fallback;
    }
    return strtod(value, NULL);
}

static int qw_xps_resolve_image(QwArena *arena, const char *page_name,
                                const char *source, char *out, size_t capacity) {
    const char *slash;
    size_t directory;
    if (source == NULL || out == NULL || capacity == 0u) {
        return 0;
    }
    if (source[0] == '/') {
        source++;
    }
    slash = strrchr(page_name, '/');
    directory = slash != NULL ? (size_t)(slash - page_name + 1) : 0u;
    if (directory + strlen(source) + 1u > capacity) {
        return 0;
    }
    memcpy(out, page_name, directory);
    memcpy(out + directory, source, strlen(source) + 1u);
    (void)arena;
    return 1;
}

static int qw_xps_add_text(QwArena *arena, QwFixedPage *page,
                           const QwXmlNode *glyphs) {
    const char *text = qw_xml_attr_any(glyphs, "UnicodeString");
    double x = qw_xps_number(glyphs, "OriginX", 0.0);
    double y = qw_xps_number(glyphs, "OriginY", 0.0);
    double size = qw_xps_number(glyphs, "FontRenderingEmSize", 12.0);
    QwFixedBlock *block;
    QwFixedTextRun *run;
    if (text == NULL || text[0] == '\0') {
        return QW_STATUS_OK;
    }
    block = qw_fixed_page_add_block(page, QW_FIXED_TEXT);
    if (block == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    block->bbox.x0 = x;
    block->bbox.y0 = y;
    block->bbox.x1 = x + (double)strlen(text) * size * 0.5;
    block->bbox.y1 = y + size;
    block->confidence = 0.95;
    block->has_confidence = 1;
    run = qw_fixed_block_add_text_run(block);
    if (run == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    run->text = qw_arena_strdup(arena, text);
    run->bbox = block->bbox;
    run->font_size = size;
    return run->text != NULL ? QW_STATUS_OK : QW_STATUS_ERR_OUT_OF_MEMORY;
}

static int qw_xps_add_image(QwArena *arena, QwFixedPage *page, QwZip *zip,
                            const char *page_name, const char *source) {
    char resolved[512];
    const QwZipEntry *entry;
    QwBuffer data;
    QwError error;
    QwLimits limits;
    QwFixedBlock *block;
    uint8_t *copy;
    int status;

    if (!qw_xps_resolve_image(arena, page_name, source, resolved,
                              sizeof(resolved))) {
        return QW_STATUS_OK;
    }
    entry = qw_zip_find(zip, resolved);
    if (entry == NULL) {
        return QW_STATUS_OK;
    }
    qw_limits_init(&limits);
    qw_limits_apply_defaults(&limits);
    qw_buffer_init(&data);
    qw_error_clear(&error);
    status = qw_zip_read(zip, entry, &data, &error);
    if (status != QW_STATUS_OK || data.size == 0u) {
        qw_buffer_free(&data);
        return QW_STATUS_OK;
    }
    block = qw_fixed_page_add_block(page, QW_FIXED_IMAGE);
    if (block == NULL) {
        qw_buffer_free(&data);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    copy = (uint8_t *)qw_arena_alloc(arena, data.size, 1);
    if (copy == NULL) {
        qw_buffer_free(&data);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, data.data, data.size);
    block->bbox.x0 = 0.0;
    block->bbox.y0 = 0.0;
    block->bbox.x1 = page->width;
    block->bbox.y1 = page->height;
    block->image.data = copy;
    block->image.size = data.size;
    block->image.name = qw_arena_strdup(arena, resolved);
    block->image.media_type =
        qw_arena_strdup(arena, qw_xps_media_type(resolved));
    block->image.pixel_width = 0u;
    block->image.pixel_height = 0u;
    qw_buffer_free(&data);
    if (block->image.name == NULL || block->image.media_type == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    return QW_STATUS_OK;
}

static int qw_xps_collect(QwArena *arena, QwFixedPage *page, QwZip *zip,
                          const char *page_name, const QwXmlNode *node) {
    size_t index;
    const char *local;
    int status;
    if (node == NULL || node->kind != QW_XML_ELEMENT) {
        return QW_STATUS_OK;
    }
    local = node->local;
    if (local != NULL && strcmp(local, "Glyphs") == 0) {
        status = qw_xps_add_text(arena, page, node);
        if (status != QW_STATUS_OK) {
            return status;
        }
    } else if (local != NULL && strcmp(local, "ImageBrush") == 0) {
        status = qw_xps_add_image(arena, page, zip, page_name,
                                  qw_xml_attr_any(node, "ImageSource"));
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    for (index = 0; index < node->child_count; index++) {
        status = qw_xps_collect(arena, page, zip, page_name,
                                node->children[index]);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return QW_STATUS_OK;
}

static int qw_xps_read(const QwProvider *provider, QwSource *source,
                       const QwReadOptions *options,
                       QwDocumentBuilder *builder, QwReport *report) {
    QwBuffer raw;
    QwLimits limits;
    QwError error;
    QwArena *arena;
    QwZip *zip;
    QwMetadata *metadata;
    size_t entry_index;
    size_t page_count = 0u;
    int status;

    (void)provider;
    if (options != NULL && options->has_page_range) {
        if (report != NULL) {
            qw_report_add_error(report, QW_STATUS_ERR_UNSUPPORTED,
                                "xps/page_range_unsupported",
                                "XPS page ranges are not implemented");
        }
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    qw_limits_init(&limits);
    if (options != NULL) {
        limits = options->limits;
    }
    qw_limits_apply_defaults(&limits);
    qw_buffer_init(&raw);
    qw_error_clear(&error);
    status = qw_source_read_all(source, &raw, &limits, &error);
    if (status != QW_STATUS_OK) {
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        qw_buffer_free(&raw);
        return status;
    }
    arena = qw_document_builder_arena(builder);
    zip = qw_zip_open(arena, raw.data, raw.size, &limits, &error);
    if (zip == NULL) {
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        qw_buffer_free(&raw);
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_document_builder_set_source(
        builder, "xps", raw.size, options != NULL ? options->source_path
                                                  : NULL);
    if (status == QW_STATUS_OK) {
        status = qw_document_builder_enable_view(builder, QW_VIEW_FIXED);
    }
    if (status != QW_STATUS_OK) {
        qw_zip_close(zip);
        qw_buffer_free(&raw);
        return status;
    }
    for (entry_index = 0; entry_index < qw_zip_entry_count(zip);
         entry_index++) {
        const QwZipEntry *entry = qw_zip_entry_at(zip, entry_index);
        QwBuffer xml_buffer;
        QwXmlDoc *doc;
        const QwXmlNode *root;
        QwFixedPage *page;
        double width;
        double height;
        size_t block_index;
        size_t *order;
        if (entry == NULL || !qw_xps_ends_with(entry->name, ".fpage")) {
            continue;
        }
        qw_buffer_init(&xml_buffer);
        qw_error_clear(&error);
        status = qw_zip_read(zip, entry, &xml_buffer, &error);
        if (status != QW_STATUS_OK) {
            qw_buffer_free(&xml_buffer);
            qw_zip_close(zip);
            qw_buffer_free(&raw);
            return status;
        }
        doc = qw_xml_parse(arena, xml_buffer.data, xml_buffer.size, &limits,
                           &error);
        if (doc == NULL) {
            qw_buffer_free(&xml_buffer);
            qw_zip_close(zip);
            qw_buffer_free(&raw);
            return QW_STATUS_ERR_FORMAT;
        }
        root = qw_xml_root(doc);
        width = qw_xps_number(root, "Width", 816.0);
        height = qw_xps_number(root, "Height", 1056.0);
        page = qw_builder_add_fixed_page(builder, width, height, 0);
        if (page == NULL) {
            qw_xml_close(doc);
            qw_buffer_free(&xml_buffer);
            qw_zip_close(zip);
            qw_buffer_free(&raw);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        status = qw_xps_collect(arena, page, zip, entry->name, root);
        if (status != QW_STATUS_OK) {
            qw_xml_close(doc);
            qw_buffer_free(&xml_buffer);
            qw_zip_close(zip);
            qw_buffer_free(&raw);
            return status;
        }
        if (page->block_count > 0u) {
            order = (size_t *)qw_arena_alloc(
                arena, page->block_count * sizeof(size_t), 8);
            if (order == NULL) {
                qw_xml_close(doc);
                qw_buffer_free(&xml_buffer);
                qw_zip_close(zip);
                qw_buffer_free(&raw);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            for (block_index = 0; block_index < page->block_count;
                 block_index++) {
                order[block_index] = block_index;
            }
            (void)qw_fixed_page_set_reading_order(
                page, order, page->block_count, 0.95, 1);
        }
        page_count++;
        qw_xml_close(doc);
        qw_buffer_free(&xml_buffer);
    }
    metadata = qw_document_builder_metadata(builder);
    if (metadata != NULL) {
        metadata->title = qw_arena_strdup(
            arena, qw_xps_basename(options != NULL ? options->source_path
                                                   : NULL));
        metadata->page_count = page_count;
        metadata->has_page_count = 1;
    }
    if (report != NULL) {
        QwMetrics *metrics = qw_report_metrics(report);
        metrics->bytes_read = raw.size;
        metrics->pages = page_count;
    }
    qw_zip_close(zip);
    qw_buffer_free(&raw);
    return page_count > 0u ? QW_STATUS_OK : QW_STATUS_ERR_EMPTY;
}

static const QwProvider qw_xps_provider_descriptor = {
    "xps",
    "1",
    qw_xps_formats,
    1,
    qw_xps_extensions,
    1,
    {QW_VIEW_MASK(QW_VIEW_FIXED), QW_TIER_T2, QW_QUALITY_B, 0, qw_xps_read},
    {NULL, 0, QW_VIEW_MASK(QW_VIEW_FIXED), QW_VIEW_MASK(QW_VIEW_FIXED), 0,
     QW_TIER_T3, QW_QUALITY_C, NULL},
    {0, 0, 0, 0, 0, 0, 0},
    {"corpus/quirewise-xps/xps@1.0", NULL, 0, "reports/quirewise-xps/xps.json"},
    NULL,
    0};

const QwProvider *quirewise_xps_provider(void) {
    return &qw_xps_provider_descriptor;
}

QwStatus quirewise_xps_register(QwError *error) {
    return qw_registry_register(&qw_xps_provider_descriptor, error);
}
