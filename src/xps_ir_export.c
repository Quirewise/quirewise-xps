/* M5 XPS QWIR -> deterministic OPC package writer for the supported subset. */
#include "quirewise/xps/xps_ir.h"

#include "quirewise/core/zip_write.h"
#include "xps_ir_util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QW_XPS_EXPORT_SCALE 0.75

enum {
    QW_XPS_EXPORT_IMAGE = 1,
    QW_XPS_EXPORT_FONT = 2
};

typedef struct QwXpsExportedResource {
    QwirObjectId object;
    int kind;
    char path[96];
    const uint8_t *data;
    size_t size;
} QwXpsExportedResource;

typedef struct QwXpsExportedPage {
    QwirObjectId object;
    int64_t order;
    double width, height;
} QwXpsExportedPage;

typedef struct QwXpsExportedDraw {
    QwirObjectId object;
    int kind;
    size_t page_index;
    int64_t order;
} QwXpsExportedDraw;

typedef struct QwXpsExport {
    const QwirSnapshot *snapshot;
    const QwirXpsDialectIds *ids;
    QwXpsExportedPage *pages;
    size_t page_count;
    QwXpsExportedDraw *draws;
    size_t draw_count, draw_capacity;
    QwXpsExportedResource *resources;
    size_t resource_count, resource_capacity;
    size_t next_image, next_font;
} QwXpsExport;

typedef struct QwXpsExportClip {
    int present;
    double x, y, width, height;
} QwXpsExportClip;

static int qw_xps_export_prop(const QwirSnapshot *snapshot, QwirObjectId object,
                              const char *key, QwirValueKind kind,
                              QwirValue *out) {
    QwirValue value;
    if (qwir_snapshot_get_property(snapshot, object, key, &value) != QWIR_OK ||
        value.kind != kind) return 0;
    *out = value;
    return 1;
}

static int qw_xps_export_length(const QwirSnapshot *snapshot, QwirObjectId object,
                                const char *key, double *out) {
    QwirValue value;
    if (!qw_xps_export_prop(snapshot, object, key, QWIR_VALUE_LENGTH, &value) ||
        !isfinite(value.as.number)) return 0;
    *out = value.as.number;
    return 1;
}

static int qw_xps_export_float(const QwirSnapshot *snapshot, QwirObjectId object,
                               const char *key, double *out) {
    QwirValue value;
    if (!qw_xps_export_prop(snapshot, object, key, QWIR_VALUE_FLOAT, &value) ||
        !isfinite(value.as.number)) return 0;
    *out = value.as.number;
    return 1;
}

static int qw_xps_export_ref(const QwirSnapshot *snapshot, QwirObjectId object,
                             const char *key, QwirTypeId type, QwirObjectId *out) {
    QwirValue value;
    if (!qw_xps_export_prop(snapshot, object, key, QWIR_VALUE_OBJECT_REF, &value) ||
        value.type != type || value.as.object == QWIR_OBJECT_ID_NONE) return 0;
    *out = value.as.object;
    return 1;
}

static QwirStatus qw_xps_export_read_clip(const QwirSnapshot *snapshot,
                                          QwirObjectId draw, QwXpsExportClip *clip) {
    static const char *const keys[4] = {
        "clip_x", "clip_y", "clip_width", "clip_height"
    };
    size_t i;
    int present = 0;
    memset(clip, 0, sizeof(*clip));
    for (i = 0u; i < 4u; ++i) {
        QwirValue probe;
        QwirStatus status = qwir_snapshot_get_property(snapshot, draw, keys[i], &probe);
        if (status == QWIR_OK) ++present;
        else if (status != QWIR_E_NOT_FOUND) return QWIR_E_CORRUPT;
    }
    if (present == 0) return QWIR_OK;
    if (present != 4 ||
        !qw_xps_export_length(snapshot, draw, keys[0], &clip->x) ||
        !qw_xps_export_length(snapshot, draw, keys[1], &clip->y) ||
        !qw_xps_export_length(snapshot, draw, keys[2], &clip->width) ||
        !qw_xps_export_length(snapshot, draw, keys[3], &clip->height) ||
        clip->width <= 0.0 || clip->height <= 0.0) return QWIR_E_CORRUPT;
    clip->present = 1;
    return QWIR_OK;
}

static QwirStatus qw_xps_export_append(QwBuffer *buffer, const void *data,
                                       size_t size) {
    return qw_buffer_append(buffer, data, size) == QW_STATUS_OK
               ? QWIR_OK : QWIR_E_NOMEM;
}

static QwirStatus qw_xps_export_text(QwBuffer *buffer, const char *text) {
    return qw_xps_export_append(buffer, text, strlen(text));
}

static QwirStatus qw_xps_export_number(QwBuffer *buffer, double value,
                                       double scale) {
    char number[64];
    int written;
    if (fabs(value) < 1e-15) value = 0.0;
    written = snprintf(number, sizeof(number), "%.17g", value * scale);
    if (written <= 0 || (size_t)written >= sizeof(number)) return QWIR_E_NOMEM;
    return qw_xps_export_append(buffer, number, (size_t)written);
}

static QwirStatus qw_xps_export_dip(QwBuffer *buffer, double points) {
    return qw_xps_export_number(buffer, points, 1.0 / QW_XPS_EXPORT_SCALE);
}

static int qw_xps_export_hex(double r, double g, double b, double alpha,
                             char out[10]) {
    int ri, gi, bi, ai;
    if (r < 0.0 || r > 1.0 || g < 0.0 || g > 1.0 ||
        b < 0.0 || b > 1.0 || alpha < 0.0 || alpha > 1.0) return 0;
    ri = (int)floor(r * 255.0 + 0.5);
    gi = (int)floor(g * 255.0 + 0.5);
    bi = (int)floor(b * 255.0 + 0.5);
    ai = (int)floor(alpha * 255.0 + 0.5);
    if (ai == 255) (void)snprintf(out, 10, "#%02X%02X%02X", ri, gi, bi);
    else (void)snprintf(out, 10, "#%02X%02X%02X%02X", ai, ri, gi, bi);
    return 1;
}

static int qw_xps_export_xml_text(QwBuffer *buffer, const uint8_t *data,
                                  size_t size) {
    size_t i;
    for (i = 0u; i < size; ++i) {
        const char *escape = NULL;
        switch (data[i]) {
            case '&': escape = "&amp;"; break;
            case '<': escape = "&lt;"; break;
            case '>': escape = "&gt;"; break;
            case '"': escape = "&quot;"; break;
            case '\'': escape = "&apos;"; break;
            default:
                if (data[i] < 0x20u) return 0;
                break;
        }
        if (escape != NULL) {
            if (qw_xps_export_text(buffer, escape) != QWIR_OK) return -1;
        } else if (qw_buffer_append_byte(buffer, data[i]) != QW_STATUS_OK) {
            return -1;
        }
    }
    return 1;
}

static QwXpsExportedResource *qw_xps_export_find_resource(
    QwXpsExport *export, QwirObjectId object) {
    size_t i;
    for (i = 0u; i < export->resource_count; ++i) {
        if (export->resources[i].object == object) return &export->resources[i];
    }
    return NULL;
}

static const char *qw_xps_export_image_extension(const char *media, size_t size) {
    if (size == 9u && memcmp(media, "image/png", 9u) == 0) return "png";
    if (size == 10u && (memcmp(media, "image/jpeg", 10u) == 0 ||
                        memcmp(media, "image/jpg", 10u) == 0)) return "jpg";
    if (size == 10u && memcmp(media, "image/tiff", 10u) == 0) return "tif";
    if (size == 18u && memcmp(media, "image/vnd.ms-photo", 18u) == 0) return "wdp";
    return NULL;
}

static QwirStatus qw_xps_export_add_resource(QwXpsExport *export,
                                             QwirObjectId object, int kind,
                                             QwXpsExportedResource **out) {
    QwXpsExportedResource *resource = qw_xps_export_find_resource(export, object);
    QwirValue media, data;
    const char *extension;
    if (resource != NULL) {
        *out = resource;
        return QWIR_OK;
    }
    if (!qw_xps_export_prop(export->snapshot, object, "media_type",
                            QWIR_VALUE_STRING, &media) ||
        !qw_xps_export_prop(export->snapshot, object, "data",
                            QWIR_VALUE_BYTES, &data) ||
        data.as.bytes.data == NULL || data.as.bytes.size == 0u ||
        media.as.string.data == NULL) return QWIR_E_CORRUPT;
    if (export->resource_count == export->resource_capacity) {
        size_t capacity = export->resource_capacity == 0u ? 8u
                                                          : export->resource_capacity * 2u;
        QwXpsExportedResource *grown = (QwXpsExportedResource *)realloc(
            export->resources, capacity * sizeof(*grown));
        if (grown == NULL) return QWIR_E_NOMEM;
        export->resources = grown;
        export->resource_capacity = capacity;
    }
    resource = &export->resources[export->resource_count];
    memset(resource, 0, sizeof(*resource));
    resource->object = object;
    resource->kind = kind;
    resource->data = data.as.bytes.data;
    resource->size = data.as.bytes.size;
    if (kind == QW_XPS_EXPORT_IMAGE) {
        extension = qw_xps_export_image_extension(media.as.string.data,
                                                  media.as.string.size);
        if (extension == NULL) return QWIR_E_UNSUPPORTED;
        ++export->next_image;
        (void)snprintf(resource->path, sizeof(resource->path),
                       "Resources/Images/image-%zu.%s", export->next_image, extension);
    } else {
        if (media.as.string.size != 8u ||
            memcmp(media.as.string.data, "font/ttf", 8u) != 0) {
            return QWIR_E_UNSUPPORTED;
        }
        ++export->next_font;
        (void)snprintf(resource->path, sizeof(resource->path),
                       "Resources/Fonts/font-%zu.ttf", export->next_font);
    }
    ++export->resource_count;
    *out = resource;
    return QWIR_OK;
}

static QwirStatus qw_xps_export_begin_clip(QwBuffer *buffer,
                                           const QwXpsExportClip *clip) {
    QwirStatus status;
    if (!clip->present) return QWIR_OK;
    status = qw_xps_export_text(buffer,
        " <Canvas><Canvas.Clip><RectangleGeometry Rect=\"");
    if (status != QWIR_OK) return status;
    if (qw_xps_export_dip(buffer, clip->x) != QWIR_OK ||
        qw_xps_export_text(buffer, ",") != QWIR_OK ||
        qw_xps_export_dip(buffer, clip->y) != QWIR_OK ||
        qw_xps_export_text(buffer, ",") != QWIR_OK ||
        qw_xps_export_dip(buffer, clip->width) != QWIR_OK ||
        qw_xps_export_text(buffer, ",") != QWIR_OK ||
        qw_xps_export_dip(buffer, clip->height) != QWIR_OK) return QWIR_E_NOMEM;
    return qw_xps_export_text(buffer, "\"/></Canvas.Clip>\n");
}

static QwirStatus qw_xps_export_rect_geometry(QwBuffer *buffer, double x,
                                              double y, double width, double height) {
    QwirStatus status;
    status = qw_xps_export_text(buffer,
        "   <Path.Data><PathGeometry><PathFigure IsClosed=\"True\" StartPoint=\"");
    if (status != QWIR_OK) return status;
    if (qw_xps_export_dip(buffer, x) != QWIR_OK ||
        qw_xps_export_text(buffer, ",") != QWIR_OK ||
        qw_xps_export_dip(buffer, y) != QWIR_OK ||
        qw_xps_export_text(buffer, "\">") != QWIR_OK) return QWIR_E_NOMEM;
    if (qw_xps_export_text(buffer, "<LineSegment Point=\"") != QWIR_OK ||
        qw_xps_export_dip(buffer, x + width) != QWIR_OK ||
        qw_xps_export_text(buffer, ",") != QWIR_OK ||
        qw_xps_export_dip(buffer, y) != QWIR_OK ||
        qw_xps_export_text(buffer, "\"/><LineSegment Point=\"") != QWIR_OK ||
        qw_xps_export_dip(buffer, x + width) != QWIR_OK ||
        qw_xps_export_text(buffer, ",") != QWIR_OK ||
        qw_xps_export_dip(buffer, y + height) != QWIR_OK ||
        qw_xps_export_text(buffer, "\"/><LineSegment Point=\"") != QWIR_OK ||
        qw_xps_export_dip(buffer, x) != QWIR_OK ||
        qw_xps_export_text(buffer, ",") != QWIR_OK ||
        qw_xps_export_dip(buffer, y + height) != QWIR_OK) return QWIR_E_NOMEM;
    return qw_xps_export_text(buffer,
        "\"/></PathFigure></PathGeometry></Path.Data>\n");
}

static QwirStatus qw_xps_export_rect(QwXpsExport *export, QwXpsExportedDraw *draw,
                                     QwBuffer *xml) {
    double x, y, width, height, rgba[4];
    QwXpsExportClip clip;
    QwirStatus status;
    char hex[10];
    status = qw_xps_export_read_clip(export->snapshot, draw->object, &clip);
    if (status != QWIR_OK) return status;
    if (!qw_xps_export_length(export->snapshot, draw->object, "x", &x) ||
        !qw_xps_export_length(export->snapshot, draw->object, "y", &y) ||
        !qw_xps_export_length(export->snapshot, draw->object, "width", &width) ||
        !qw_xps_export_length(export->snapshot, draw->object, "height", &height) ||
        width <= 0.0 || height <= 0.0 ||
        !qw_xps_export_float(export->snapshot, draw->object, "r", &rgba[0]) ||
        !qw_xps_export_float(export->snapshot, draw->object, "g", &rgba[1]) ||
        !qw_xps_export_float(export->snapshot, draw->object, "b", &rgba[2]) ||
        !qw_xps_export_float(export->snapshot, draw->object, "alpha", &rgba[3]) ||
        !qw_xps_export_hex(rgba[0], rgba[1], rgba[2], rgba[3], hex)) return QWIR_E_CORRUPT;
    status = qw_xps_export_begin_clip(xml, &clip);
    if (status != QWIR_OK) return status;
    if (qw_xps_export_text(xml, clip.present ? "  <Path Fill=\"" : " <Path Fill=\"") != QWIR_OK ||
        qw_xps_export_text(xml, hex) != QWIR_OK ||
        qw_xps_export_text(xml, "\">\n") != QWIR_OK ||
        qw_xps_export_rect_geometry(xml, x, y, width, height) != QWIR_OK ||
        qw_xps_export_text(xml, clip.present ? "  </Path>\n </Canvas>\n" : " </Path>\n") != QWIR_OK)
        return QWIR_E_NOMEM;
    return QWIR_OK;
}

static QwirStatus qw_xps_export_image(QwXpsExport *export, QwXpsExportedDraw *draw,
                                      QwBuffer *xml) {
    QwXpsExportedResource *resource = NULL;
    QwirObjectId image;
    QwXpsExportClip clip;
    double x, y, width, height, opacity;
    QwirStatus status;
    if (!qw_xps_export_ref(export->snapshot, draw->object, "image",
                           export->ids->image, &image) ||
        !qw_xps_export_length(export->snapshot, draw->object, "x", &x) ||
        !qw_xps_export_length(export->snapshot, draw->object, "y", &y) ||
        !qw_xps_export_length(export->snapshot, draw->object, "width", &width) ||
        !qw_xps_export_length(export->snapshot, draw->object, "height", &height) ||
        width <= 0.0 || height <= 0.0 ||
        !qw_xps_export_float(export->snapshot, draw->object, "opacity", &opacity) ||
        opacity < 0.0 || opacity > 1.0) return QWIR_E_CORRUPT;
    status = qw_xps_export_read_clip(export->snapshot, draw->object, &clip);
    if (status != QWIR_OK) return status;
    status = qw_xps_export_add_resource(export, image, QW_XPS_EXPORT_IMAGE, &resource);
    if (status != QWIR_OK) return status;
    status = qw_xps_export_begin_clip(xml, &clip);
    if (status != QWIR_OK) return status;
    if (qw_xps_export_text(xml, clip.present ? "  <Path>\n   <Path.Fill><ImageBrush ImageSource=\"/"
                                             : " <Path>\n  <Path.Fill><ImageBrush ImageSource=\"/") != QWIR_OK ||
        qw_xps_export_text(xml, resource->path) != QWIR_OK ||
        qw_xps_export_text(xml, "\" Viewport=\"") != QWIR_OK ||
        qw_xps_export_dip(xml, x) != QWIR_OK || qw_xps_export_text(xml, ",") != QWIR_OK ||
        qw_xps_export_dip(xml, y) != QWIR_OK || qw_xps_export_text(xml, ",") != QWIR_OK ||
        qw_xps_export_dip(xml, width) != QWIR_OK || qw_xps_export_text(xml, ",") != QWIR_OK ||
        qw_xps_export_dip(xml, height) != QWIR_OK ||
        qw_xps_export_text(xml, "\" Viewbox=\"0,0,1,1\" Opacity=\"") != QWIR_OK ||
        qw_xps_export_number(xml, opacity, 1.0) != QWIR_OK ||
        qw_xps_export_text(xml, "\"/></Path.Fill>\n") != QWIR_OK ||
        qw_xps_export_rect_geometry(xml, x, y, width, height) != QWIR_OK ||
        qw_xps_export_text(xml, clip.present ? "  </Path>\n </Canvas>\n" : " </Path>\n") != QWIR_OK)
        return QWIR_E_NOMEM;
    return QWIR_OK;
}

static QwirStatus qw_xps_export_glyphs(QwXpsExport *export, QwXpsExportedDraw *draw,
                                       QwBuffer *xml) {
    QwirValue text, font_probe;
    QwXpsExportedResource *font = NULL;
    QwXpsExportClip clip;
    double x, y, size, rgba[4];
    QwirStatus status;
    QwirStatus font_status;
    char hex[10];
    int escaped;
    status = qw_xps_export_read_clip(export->snapshot, draw->object, &clip);
    if (status != QWIR_OK) return status;
    if (!qw_xps_export_length(export->snapshot, draw->object, "x", &x) ||
        !qw_xps_export_length(export->snapshot, draw->object, "y", &y) ||
        !qw_xps_export_length(export->snapshot, draw->object, "font_size", &size) ||
        size <= 0.0 ||
        !qw_xps_export_float(export->snapshot, draw->object, "r", &rgba[0]) ||
        !qw_xps_export_float(export->snapshot, draw->object, "g", &rgba[1]) ||
        !qw_xps_export_float(export->snapshot, draw->object, "b", &rgba[2]) ||
        !qw_xps_export_float(export->snapshot, draw->object, "alpha", &rgba[3]) ||
        !qw_xps_export_hex(rgba[0], rgba[1], rgba[2], rgba[3], hex) ||
        !qw_xps_export_prop(export->snapshot, draw->object, "text",
                            QWIR_VALUE_STRING, &text)) return QWIR_E_CORRUPT;
    font_status = qwir_snapshot_get_property(export->snapshot, draw->object,
                                             "font", &font_probe);
    if (font_status == QWIR_OK) {
        QwirObjectId font_object;
        if (font_probe.kind != QWIR_VALUE_OBJECT_REF ||
            font_probe.type != export->ids->font ||
            !qw_xps_export_ref(export->snapshot, draw->object, "font",
                               export->ids->font, &font_object)) return QWIR_E_CORRUPT;
        status = qw_xps_export_add_resource(export, font_object,
                                            QW_XPS_EXPORT_FONT, &font);
        if (status != QWIR_OK) return status;
    } else if (font_status != QWIR_E_NOT_FOUND) {
        return QWIR_E_CORRUPT;
    }
    status = qw_xps_export_begin_clip(xml, &clip);
    if (status != QWIR_OK) return status;
    if (qw_xps_export_text(xml, clip.present ? "  <Glyphs OriginX=\"" : " <Glyphs OriginX=\"") != QWIR_OK ||
        qw_xps_export_dip(xml, x) != QWIR_OK ||
        qw_xps_export_text(xml, "\" OriginY=\"") != QWIR_OK ||
        qw_xps_export_dip(xml, y) != QWIR_OK ||
        qw_xps_export_text(xml, "\" FontRenderingEmSize=\"") != QWIR_OK ||
        qw_xps_export_dip(xml, size) != QWIR_OK ||
        qw_xps_export_text(xml, "\"") != QWIR_OK) return QWIR_E_NOMEM;
    if (font != NULL) {
        if (qw_xps_export_text(xml, " FontUri=\"/") != QWIR_OK ||
            qw_xps_export_text(xml, font->path) != QWIR_OK ||
            qw_xps_export_text(xml, "\"") != QWIR_OK) return QWIR_E_NOMEM;
    }
    if (qw_xps_export_text(xml, " UnicodeString=\"") != QWIR_OK) return QWIR_E_NOMEM;
    escaped = qw_xps_export_xml_text(xml, (const uint8_t *)text.as.string.data,
                                     text.as.string.size);
    if (escaped < 0) return QWIR_E_NOMEM;
    if (escaped == 0) return QWIR_E_UNSUPPORTED;
    if (qw_xps_export_text(xml, "\" Fill=\"") != QWIR_OK ||
        qw_xps_export_text(xml, hex) != QWIR_OK ||
        qw_xps_export_text(xml, clip.present ? "\"/>\n </Canvas>\n" : "\"/>\n") != QWIR_OK)
        return QWIR_E_NOMEM;
    return QWIR_OK;
}

static int qw_xps_export_page_compare(const void *a, const void *b) {
    const QwXpsExportedPage *left = (const QwXpsExportedPage *)a;
    const QwXpsExportedPage *right = (const QwXpsExportedPage *)b;
    if (left->order < right->order) return -1;
    if (left->order > right->order) return 1;
    return 0;
}

static int qw_xps_export_draw_compare(const void *a, const void *b) {
    const QwXpsExportedDraw *left = (const QwXpsExportedDraw *)a;
    const QwXpsExportedDraw *right = (const QwXpsExportedDraw *)b;
    if (left->page_index < right->page_index) return -1;
    if (left->page_index > right->page_index) return 1;
    if (left->order < right->order) return -1;
    if (left->order > right->order) return 1;
    return 0;
}

static QwirStatus qw_xps_export_collect(QwXpsExport *export) {
    uint32_t index, total = qwir_snapshot_object_count(export->snapshot);
    size_t i, j;
    export->pages = (QwXpsExportedPage *)calloc(total == 0u ? 1u : total,
                                                sizeof(*export->pages));
    if (export->pages == NULL) return QWIR_E_NOMEM;
    /* Error classification must not depend on object traversal order: an
       unsupported preserved Issue in any position outranks a placeholder or
       other malformed object encountered earlier. */
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        if (qwir_snapshot_object_at(export->snapshot, index, &info) == QWIR_OK &&
            info.type == export->ids->issue) return QWIR_E_UNSUPPORTED;
    }
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        QwirValue value;
        QwXpsExportedPage *page;
        if (qwir_snapshot_object_at(export->snapshot, index, &info) != QWIR_OK) continue;
        if (info.type != export->ids->page) continue;
        page = &export->pages[export->page_count];
        memset(page, 0, sizeof(*page));
        page->object = info.id;
        if (!qw_xps_export_prop(export->snapshot, info.id, "present",
                                QWIR_VALUE_BOOL, &value) || !value.as.boolean ||
            !qw_xps_export_prop(export->snapshot, info.id, "order",
                                QWIR_VALUE_INT, &value) || value.as.integer < 0 ||
            !qw_xps_export_length(export->snapshot, info.id, "width", &page->width) ||
            !qw_xps_export_length(export->snapshot, info.id, "height", &page->height) ||
            page->width <= 0.0 || page->height <= 0.0) return QWIR_E_CORRUPT;
        page->order = value.as.integer;
        ++export->page_count;
    }
    if (export->page_count == 0u) return QWIR_E_UNSUPPORTED;
    qsort(export->pages, export->page_count, sizeof(*export->pages),
          qw_xps_export_page_compare);
    for (i = 0u; i < export->page_count; ++i) {
        if (export->pages[i].order != (int64_t)i) return QWIR_E_CORRUPT;
    }
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        int kind = 0;
        QwirObjectId page_object;
        QwirValue order_value;
        QwXpsExportedDraw *draw;
        size_t page_index = export->page_count;
        if (qwir_snapshot_object_at(export->snapshot, index, &info) != QWIR_OK) continue;
        if (info.type == export->ids->rect_fill) kind = 1;
        else if (info.type == export->ids->image_draw) kind = 2;
        else if (info.type == export->ids->glyph_draw) kind = 3;
        else continue;
        if (!qw_xps_export_ref(export->snapshot, info.id, "page",
                               export->ids->page, &page_object) ||
            !qw_xps_export_prop(export->snapshot, info.id, "order",
                                QWIR_VALUE_INT, &order_value) || order_value.as.integer < 0)
            return QWIR_E_CORRUPT;
        for (i = 0u; i < export->page_count; ++i) {
            if (export->pages[i].object == page_object) { page_index = i; break; }
        }
        if (page_index == export->page_count) return QWIR_E_CORRUPT;
        if (export->draw_count == export->draw_capacity) {
            size_t capacity = export->draw_capacity == 0u ? 16u : export->draw_capacity * 2u;
            QwXpsExportedDraw *grown = (QwXpsExportedDraw *)realloc(
                export->draws, capacity * sizeof(*grown));
            if (grown == NULL) return QWIR_E_NOMEM;
            export->draws = grown;
            export->draw_capacity = capacity;
        }
        draw = &export->draws[export->draw_count++];
        draw->object = info.id;
        draw->kind = kind;
        draw->page_index = page_index;
        draw->order = order_value.as.integer;
    }
    if (export->draw_count > 1u) {
        qsort(export->draws, export->draw_count, sizeof(*export->draws),
              qw_xps_export_draw_compare);
        for (j = 1u; j < export->draw_count; ++j) {
            if (export->draws[j - 1u].page_index == export->draws[j].page_index &&
                export->draws[j - 1u].order == export->draws[j].order)
                return QWIR_E_CORRUPT;
        }
    }
    return QWIR_OK;
}

static const char qw_xps_export_content_types[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">\n"
    " <Default Extension=\"fdseq\" ContentType=\"application/vnd.ms-package.xps-fixeddocumentsequence+xml\"/>\n"
    " <Default Extension=\"fdoc\" ContentType=\"application/vnd.ms-package.xps-fixeddocument+xml\"/>\n"
    " <Default Extension=\"fpage\" ContentType=\"application/vnd.ms-package.xps-fixedpage+xml\"/>\n"
    " <Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>\n"
    " <Default Extension=\"png\" ContentType=\"image/png\"/>\n"
    " <Default Extension=\"jpg\" ContentType=\"image/jpeg\"/>\n"
    " <Default Extension=\"tif\" ContentType=\"image/tiff\"/>\n"
    " <Default Extension=\"wdp\" ContentType=\"image/vnd.ms-photo\"/>\n"
    " <Default Extension=\"ttf\" ContentType=\"application/x-font-ttf\"/>\n";

static const char qw_xps_export_root_rels[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">\n"
    " <Relationship Id=\"rId1\" Type=\"http://schemas.microsoft.com/xps/2005/06/fixedrepresentation\" Target=\"/FixedDocumentSequence.fdseq\"/>\n";

static const char qw_xps_export_sequence[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<FixedDocumentSequence xmlns=\"http://schemas.microsoft.com/xps/2005/06\">\n"
    " <DocumentReference Source=\"/Documents/1/FixedDocument.fdoc\"/>\n"
    "</FixedDocumentSequence>\n";

QwirStatus qwir_xps_export_qwir(const QwirSnapshot *snapshot,
                                const QwirXpsDialectIds *ids,
                                uint8_t **out_data, size_t *out_size) {
    QwXpsExport export;
    QwBuffer *page_xml = NULL;
    QwBuffer document, types, rels;
    QwirValue core = {0};
    QwBuffer output;
    QwArena *arena = NULL;
    QwZipWriter *writer = NULL;
    QwirStatus status = QWIR_OK;
    size_t i, draw_index = 0u;
    if (out_size != NULL) *out_size = 0u;
    if (out_data == NULL) return QWIR_E_INVALID_ARGUMENT;
    *out_data = NULL;
    if (out_size == NULL) return QWIR_E_INVALID_ARGUMENT;
    if (snapshot == NULL || ids == NULL ||
        ids->page == QWIR_TYPE_ID_NONE || ids->image == QWIR_TYPE_ID_NONE ||
        ids->font == QWIR_TYPE_ID_NONE || ids->rect_fill == QWIR_TYPE_ID_NONE ||
        ids->image_draw == QWIR_TYPE_ID_NONE || ids->glyph_draw == QWIR_TYPE_ID_NONE ||
        ids->issue == QWIR_TYPE_ID_NONE) return QWIR_E_INVALID_ARGUMENT;
    memset(&export, 0, sizeof(export));
    export.snapshot = snapshot;
    export.ids = ids;
    qw_buffer_init(&document);
    qw_buffer_init(&types);
    qw_buffer_init(&rels);
    qw_buffer_init(&output);
    status = qw_xps_export_collect(&export);
    if (status != QWIR_OK) goto done;
    page_xml = (QwBuffer *)calloc(export.page_count, sizeof(*page_xml));
    if (page_xml == NULL) { status = QWIR_E_NOMEM; goto done; }
    for (i = 0u; i < export.page_count; ++i) {
        QwBuffer *xml = &page_xml[i];
        const QwXpsExportedPage *page = &export.pages[i];
        qw_buffer_init(xml);
        status = qw_xps_export_text(xml,
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<FixedPage xmlns=\"http://schemas.microsoft.com/xps/2005/06\" Width=\"");
        if (status == QWIR_OK) status = qw_xps_export_dip(xml, page->width);
        if (status == QWIR_OK) status = qw_xps_export_text(xml, "\" Height=\"");
        if (status == QWIR_OK) status = qw_xps_export_dip(xml, page->height);
        if (status == QWIR_OK) status = qw_xps_export_text(xml, "\">\n");
        while (status == QWIR_OK && draw_index < export.draw_count &&
               export.draws[draw_index].page_index == i) {
            QwXpsExportedDraw *draw = &export.draws[draw_index++];
            if (draw->kind == 1) status = qw_xps_export_rect(&export, draw, xml);
            else if (draw->kind == 2) status = qw_xps_export_image(&export, draw, xml);
            else status = qw_xps_export_glyphs(&export, draw, xml);
        }
        if (status == QWIR_OK) status = qw_xps_export_text(xml, "</FixedPage>\n");
        if (status != QWIR_OK) goto done;
    }
    status = qw_xps_export_text(&document,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<FixedDocument xmlns=\"http://schemas.microsoft.com/xps/2005/06\">\n");
    for (i = 0u; status == QWIR_OK && i < export.page_count; ++i) {
        char reference[128];
        (void)snprintf(reference, sizeof(reference),
                       " <PageContent Source=\"/Documents/1/Pages/%zu.fpage\" Width=\"", i + 1u);
        status = qw_xps_export_text(&document, reference);
        if (status == QWIR_OK) status = qw_xps_export_dip(&document, export.pages[i].width);
        if (status == QWIR_OK) status = qw_xps_export_text(&document, "\" Height=\"");
        if (status == QWIR_OK) status = qw_xps_export_dip(&document, export.pages[i].height);
        if (status == QWIR_OK) status = qw_xps_export_text(&document, "\"/>\n");
    }
    if (status == QWIR_OK) status = qw_xps_export_text(&document, "</FixedDocument>\n");
    if (status != QWIR_OK) goto done;
    arena = qw_arena_create(65536u);
    if (arena == NULL) { status = QWIR_E_NOMEM; goto done; }
    writer = qw_zip_writer_create(arena);
    if (writer == NULL) { status = QWIR_E_NOMEM; goto done; }
    for (i = 0u; i < export.page_count; ++i) {
        QwirValue value;
        status = qwir_snapshot_get_property(snapshot, export.pages[i].object,
                                            "core_properties_xml", &value);
        if (status == QWIR_E_NOT_FOUND) continue;
        if (status != QWIR_OK || value.kind != QWIR_VALUE_BYTES ||
            core.kind == QWIR_VALUE_BYTES) { status = QWIR_E_CORRUPT; goto done; }
        status = qw_xps_check_core_xml(value.as.bytes.data, value.as.bytes.size);
        if (status != QWIR_OK) goto done;
        core = value;
    }
    status = qw_xps_export_text(&types, qw_xps_export_content_types);
    if (status == QWIR_OK) status = qw_xps_export_text(&rels, qw_xps_export_root_rels);
    if (status != QWIR_OK) goto done;
    if (core.kind == QWIR_VALUE_BYTES) {
        status = qw_xps_export_text(&types,
            " <Override PartName=\"/docProps/core.xml\" "
            "ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/>\n");
        if (status == QWIR_OK) status = qw_xps_export_text(&rels,
            " <Relationship Id=\"rId2\" Type=\"" QW_XPS_CORE_REL "\" Target=\"/docProps/core.xml\"/>\n");
        if (status != QWIR_OK) goto done;
    }
    status = qw_xps_export_text(&types, "</Types>\n");
    if (status == QWIR_OK) status = qw_xps_export_text(&rels, "</Relationships>\n");
    if (status != QWIR_OK) goto done;
    if (qw_zip_writer_add(writer, "[Content_Types].xml", types.data, types.size) != QW_STATUS_OK ||
        qw_zip_writer_add(writer, "_rels/.rels", rels.data, rels.size) != QW_STATUS_OK ||
        (core.kind == QWIR_VALUE_BYTES &&
         qw_zip_writer_add(writer, "docProps/core.xml", core.as.bytes.data,
                           core.as.bytes.size) != QW_STATUS_OK) ||
        qw_zip_writer_add(writer, "FixedDocumentSequence.fdseq", qw_xps_export_sequence,
                          sizeof(qw_xps_export_sequence) - 1u) != QW_STATUS_OK ||
        qw_zip_writer_add(writer, "Documents/1/FixedDocument.fdoc", document.data,
                          document.size) != QW_STATUS_OK) {
        status = QWIR_E_NOMEM; goto done;
    }
    for (i = 0u; i < export.page_count; ++i) {
        char path[64];
        (void)snprintf(path, sizeof(path), "Documents/1/Pages/%zu.fpage", i + 1u);
        if (qw_zip_writer_add(writer, path, page_xml[i].data, page_xml[i].size) !=
            QW_STATUS_OK) { status = QWIR_E_NOMEM; goto done; }
    }
    for (i = 0u; i < export.resource_count; ++i) {
        if (qw_zip_writer_add(writer, export.resources[i].path,
                              export.resources[i].data,
                              export.resources[i].size) != QW_STATUS_OK) {
            status = QWIR_E_NOMEM; goto done;
        }
    }
    if (qw_zip_writer_finish(writer, &output) != QW_STATUS_OK) {
        status = QWIR_E_NOMEM; goto done;
    }
    *out_data = output.data;
    *out_size = output.size;
    qw_buffer_init(&output);
    status = QWIR_OK;

done:
    if (page_xml != NULL) {
        for (i = 0u; i < export.page_count; ++i) qw_buffer_free(&page_xml[i]);
        free(page_xml);
    }
    free(export.pages);
    free(export.draws);
    free(export.resources);
    qw_buffer_free(&types);
    qw_buffer_free(&rels);
    qw_buffer_free(&document);
    qw_buffer_free(&output);
    if (arena != NULL) qw_arena_destroy(arena);
    if (status != QWIR_OK) {
        *out_data = NULL;
        *out_size = 0u;
    }
    return status;
}

void qwir_xps_export_free(uint8_t *data) {
    free(data);
}
