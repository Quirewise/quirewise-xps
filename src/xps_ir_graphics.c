/* M5 XPS QWIR -> Graphics projection. No PDF or SDK type is involved. */
#include "quirewise/xps/xps_ir.h"

#include "quirewise/font/font.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    QW_XPS_DRAW_RECT = 1,
    QW_XPS_DRAW_IMAGE = 2,
    QW_XPS_DRAW_GLYPH = 3
};

typedef struct QwXpsProjectedDraw {
    int kind;
    int64_t order;
    QwirObjectId object;
} QwXpsProjectedDraw;

typedef struct QwXpsProjectedImage {
    QwirObjectId object;
    uint32_t index;
} QwXpsProjectedImage;

typedef struct QwXpsProjector {
    const QwirSnapshot *snapshot;
    const QwirXpsDialectIds *ids;
    QgrDisplayList *list;
    double page_height;
    const char *page_source;
    QwReport *report;
    uint32_t commands_emitted;
} QwXpsProjector;

typedef struct QwXpsClip {
    int present;
    double x, y, width, height;
} QwXpsClip;

static QwStatus qw_xps_from_qgr(QgrStatus status) {
    switch (status) {
        case QGR_STATUS_OK: return QW_STATUS_OK;
        case QGR_STATUS_ERR_INVALID_ARGUMENT: return QW_STATUS_ERR_FORMAT;
        case QGR_STATUS_ERR_OUT_OF_MEMORY: return QW_STATUS_ERR_OUT_OF_MEMORY;
        case QGR_STATUS_ERR_RESOURCE_LIMIT: return QW_STATUS_ERR_RESOURCE_LIMIT;
        case QGR_STATUS_ERR_UNSUPPORTED: return QW_STATUS_ERR_UNSUPPORTED;
        default: return QW_STATUS_ERR_FORMAT;
    }
}

static QwStatus qw_xps_step(QgrStatus status) {
    return qw_xps_from_qgr(status);
}

static int qw_xps_prop(const QwXpsProjector *p, QwirObjectId object,
                       const char *key, QwirValueKind kind, QwirValue *out) {
    QwirValue value;
    if (p == NULL || p->snapshot == NULL || out == NULL) return 0;
    if (qwir_snapshot_get_property(p->snapshot, object, key, &value) != QWIR_OK) {
        return 0;
    }
    if (value.kind != kind) return 0;
    *out = value;
    return 1;
}

static int qw_xps_get_length(const QwXpsProjector *p, QwirObjectId object,
                             const char *key, double *out) {
    QwirValue value;
    if (!qw_xps_prop(p, object, key, QWIR_VALUE_LENGTH, &value) ||
        !isfinite(value.as.number)) return 0;
    *out = value.as.number;
    return 1;
}

static int qw_xps_get_float(const QwXpsProjector *p, QwirObjectId object,
                            const char *key, double *out) {
    QwirValue value;
    if (!qw_xps_prop(p, object, key, QWIR_VALUE_FLOAT, &value) ||
        !isfinite(value.as.number)) return 0;
    *out = value.as.number;
    return 1;
}

static int qw_xps_get_order(const QwXpsProjector *p, QwirObjectId object,
                            int64_t *out) {
    QwirValue value;
    if (!qw_xps_prop(p, object, "order", QWIR_VALUE_INT, &value) ||
        value.as.integer < 0) return 0;
    *out = value.as.integer;
    return 1;
}

static int qw_xps_get_ref(const QwXpsProjector *p, QwirObjectId object,
                          const char *key, QwirTypeId expected, QwirObjectId *out) {
    QwirValue value;
    if (!qw_xps_prop(p, object, key, QWIR_VALUE_OBJECT_REF, &value) ||
        value.type != expected || value.as.object == QWIR_OBJECT_ID_NONE) return 0;
    *out = value.as.object;
    return 1;
}

static QwStatus qw_xps_read_clip(const QwXpsProjector *p, QwirObjectId draw,
                                 QwXpsClip *clip) {
    static const char *const keys[4] = {
        "clip_x", "clip_y", "clip_width", "clip_height"
    };
    int present = 0;
    size_t i;
    memset(clip, 0, sizeof(*clip));
    for (i = 0; i < 4u; ++i) {
        QwirValue probe;
        QwirStatus status = qwir_snapshot_get_property(p->snapshot, draw, keys[i], &probe);
        if (status == QWIR_OK) ++present;
        else if (status != QWIR_E_NOT_FOUND) return QW_STATUS_ERR_FORMAT;
    }
    if (present == 0) return QW_STATUS_OK;
    if (present != 4) return QW_STATUS_ERR_FORMAT;
    if (!qw_xps_get_length(p, draw, keys[0], &clip->x) ||
        !qw_xps_get_length(p, draw, keys[1], &clip->y) ||
        !qw_xps_get_length(p, draw, keys[2], &clip->width) ||
        !qw_xps_get_length(p, draw, keys[3], &clip->height) ||
        clip->width <= 0.0 || clip->height <= 0.0) return QW_STATUS_ERR_FORMAT;
    clip->present = 1;
    return QW_STATUS_OK;
}

static int qw_xps_draw_compare(const void *a, const void *b) {
    const QwXpsProjectedDraw *left = (const QwXpsProjectedDraw *)a;
    const QwXpsProjectedDraw *right = (const QwXpsProjectedDraw *)b;
    if (left->order < right->order) return -1;
    if (left->order > right->order) return 1;
    return 0;
}

static QwStatus qw_xps_begin_clip(QwXpsProjector *p, const QwXpsClip *clip) {
    QgrMatrix identity = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    if (!clip->present) return QW_STATUS_OK;
    if (qw_xps_step(qgr_display_list_save_state(p->list)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (qw_xps_step(qgr_display_list_set_transform(p->list, &identity)) != QW_STATUS_OK ||
        qw_xps_step(qgr_display_list_rect(p->list, clip->x,
                     p->page_height - (clip->y + clip->height),
                     clip->width, clip->height)) != QW_STATUS_OK ||
        qw_xps_step(qgr_display_list_clip(p->list, QGR_FILL_RULE_NONZERO)) != QW_STATUS_OK ||
        qw_xps_step(qgr_display_list_end_path(p->list)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    return QW_STATUS_OK;
}

static QwStatus qw_xps_end_clip(QwXpsProjector *p, const QwXpsClip *clip) {
    if (!clip->present) return QW_STATUS_OK;
    if (qw_xps_step(qgr_display_list_restore_state(p->list)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    return QW_STATUS_OK;
}

static QwStatus qw_xps_emit_rect(QwXpsProjector *p, QwirObjectId object) {
    QgrMatrix identity = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    QwXpsClip clip;
    double x, y, width, height, r, g, b, alpha;
    QwStatus status;
    double gy;
    if (!qw_xps_get_length(p, object, "x", &x) ||
        !qw_xps_get_length(p, object, "y", &y) ||
        !qw_xps_get_length(p, object, "width", &width) ||
        !qw_xps_get_length(p, object, "height", &height) ||
        width <= 0.0 || height <= 0.0 ||
        !qw_xps_get_float(p, object, "r", &r) ||
        !qw_xps_get_float(p, object, "g", &g) ||
        !qw_xps_get_float(p, object, "b", &b) ||
        !qw_xps_get_float(p, object, "alpha", &alpha) ||
        r < 0.0 || r > 1.0 || g < 0.0 || g > 1.0 ||
        b < 0.0 || b > 1.0 || alpha < 0.0 || alpha > 1.0) {
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_xps_read_clip(p, object, &clip);
    if (status != QW_STATUS_OK) return status;
    status = qw_xps_begin_clip(p, &clip);
    if (status != QW_STATUS_OK) return status;
    gy = p->page_height - (y + height);
    status = qw_xps_step(qgr_display_list_set_transform(p->list, &identity));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_fill_color(p->list, r, g, b));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_fill_alpha(p->list, alpha));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_blend_mode(p->list, QGR_BLEND_NORMAL));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_rect(p->list, x, gy, width, height));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_fill(p->list, QGR_FILL_RULE_NONZERO));
    if (status == QW_STATUS_OK) status = qw_xps_end_clip(p, &clip);
    if (status == QW_STATUS_OK) ++p->commands_emitted;
    return status;
}

static QwStatus qw_xps_lookup_image(QwXpsProjector *p, QwirObjectId image,
                                    QwXpsProjectedImage **table,
                                    size_t *count, size_t *capacity,
                                    uint32_t *out_index) {
    size_t i;
    QwirValue media_value, data_value;
    QgrImageResource resource;
    QgrStatus qgr;
    for (i = 0; i < *count; ++i) {
        if ((*table)[i].object == image) {
            *out_index = (*table)[i].index;
            return QW_STATUS_OK;
        }
    }
    if (!qw_xps_prop(p, image, "media_type", QWIR_VALUE_STRING, &media_value) ||
        !qw_xps_prop(p, image, "data", QWIR_VALUE_BYTES, &data_value) ||
        data_value.as.bytes.size == 0u || data_value.as.bytes.data == NULL ||
        media_value.as.string.data == NULL ||
        memchr(media_value.as.string.data, '\0', media_value.as.string.size) != NULL) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (*count == *capacity) {
        size_t grown_capacity = *capacity == 0u ? 8u : *capacity * 2u;
        QwXpsProjectedImage *grown = (QwXpsProjectedImage *)realloc(
            *table, grown_capacity * sizeof(*grown));
        if (grown == NULL) return QW_STATUS_ERR_OUT_OF_MEMORY;
        *table = grown;
        *capacity = grown_capacity;
    }
    memset(&resource, 0, sizeof(resource));
    resource.data = data_value.as.bytes.data;
    resource.size = data_value.as.bytes.size;
    resource.media_type = media_value.as.string.data;
    if (media_value.as.string.size == 9u &&
        memcmp(resource.media_type, "image/png", 9u) == 0) {
        static const uint8_t signature[8] = {
            0x89u, 0x50u, 0x4eu, 0x47u, 0x0du, 0x0au, 0x1au, 0x0au
        };
        const uint8_t *bytes = data_value.as.bytes.data;
        uint32_t width, height;
        if (data_value.as.bytes.size < 33u ||
            memcmp(bytes, signature, sizeof(signature)) != 0 ||
            memcmp(bytes + 12u, "IHDR", 4u) != 0) {
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        width = ((uint32_t)bytes[16] << 24) | ((uint32_t)bytes[17] << 16) |
                ((uint32_t)bytes[18] << 8) | (uint32_t)bytes[19];
        height = ((uint32_t)bytes[20] << 24) | ((uint32_t)bytes[21] << 16) |
                 ((uint32_t)bytes[22] << 8) | (uint32_t)bytes[23];
        if (width == 0u || height == 0u) return QW_STATUS_ERR_UNSUPPORTED;
        resource.width = width;
        resource.height = height;
        resource.bits_per_component = bytes[24];
        switch (bytes[25]) {
            case 0: case 4: resource.color_components = 1; break;
            case 2: resource.color_components = 3; break;
            case 3: resource.color_components = 1; break;
            case 6: resource.color_components = 4; break;
            default: return QW_STATUS_ERR_UNSUPPORTED;
        }
        /* QgrImageResource has no alpha flag; RGB/RGBA PNG payloads are
         * retained encoded and their decoder owns alpha interpretation. */
    } else {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    qgr = qgr_display_list_add_image(p->list, &resource, out_index);
    if (qgr != QGR_STATUS_OK) return qw_xps_from_qgr(qgr);
    (*table)[*count].object = image;
    (*table)[*count].index = *out_index;
    ++*count;
    return QW_STATUS_OK;
}

static QwStatus qw_xps_emit_image(QwXpsProjector *p, QwirObjectId object,
                                  QwXpsProjectedImage **images,
                                  size_t *image_count, size_t *image_capacity) {
    QgrMatrix identity = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    QwXpsClip clip;
    QwirObjectId image_object;
    uint32_t image_index = 0u;
    double x, y, width, height, opacity;
    QwStatus status;
    double gy;
    if (!qw_xps_get_ref(p, object, "image", p->ids->image, &image_object) ||
        !qw_xps_get_length(p, object, "x", &x) ||
        !qw_xps_get_length(p, object, "y", &y) ||
        !qw_xps_get_length(p, object, "width", &width) ||
        !qw_xps_get_length(p, object, "height", &height) ||
        width <= 0.0 || height <= 0.0 ||
        !qw_xps_get_float(p, object, "opacity", &opacity) ||
        opacity < 0.0 || opacity > 1.0) {
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_xps_read_clip(p, object, &clip);
    if (status != QW_STATUS_OK) return status;
    status = qw_xps_lookup_image(p, image_object, images, image_count,
                                 image_capacity, &image_index);
    if (status != QW_STATUS_OK) return status;
    status = qw_xps_begin_clip(p, &clip);
    if (status != QW_STATUS_OK) return status;
    gy = p->page_height - (y + height);
    status = qw_xps_step(qgr_display_list_set_transform(p->list, &identity));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_fill_alpha(p->list, opacity));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_blend_mode(p->list, QGR_BLEND_NORMAL));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_draw_image(p->list, image_index,
                                                         x, gy, width, height));
    if (status == QW_STATUS_OK) status = qw_xps_end_clip(p, &clip);
    if (status == QW_STATUS_OK) ++p->commands_emitted;
    return status;
}

static QwStatus qw_xps_warn_glyph(QwXpsProjector *p, const char *detail) {
    if (p->report != NULL) {
        QwStatus warned = qw_report_add_warning(
            p->report, "xps.glyphs_not_projected",
            detail, p->page_source != NULL ? p->page_source : "xps");
        if (warned == QW_STATUS_ERR_OUT_OF_MEMORY) return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    return QW_STATUS_OK;
}

static int qw_xps_utf8_next(const uint8_t *data, size_t size, size_t *pos,
                            uint32_t *out) {
    uint32_t cp;
    size_t need, i;
    uint8_t first;
    if (*pos >= size) return 0;
    first = data[(*pos)++];
    if (first < 0x80u) { *out = first; return 1; }
    if ((first & 0xE0u) == 0xC0u) { cp = first & 0x1Fu; need = 1u; }
    else if ((first & 0xF0u) == 0xE0u) { cp = first & 0x0Fu; need = 2u; }
    else if ((first & 0xF8u) == 0xF0u) { cp = first & 0x07u; need = 3u; }
    else return 0;
    if (*pos + need > size) return 0;
    for (i = 0u; i < need; ++i) {
        uint8_t next = data[(*pos)++];
        if ((next & 0xC0u) != 0x80u) return 0;
        cp = (cp << 6) | (next & 0x3Fu);
    }
    if ((need == 1u && cp < 0x80u) || (need == 2u && cp < 0x800u) ||
        (need == 3u && cp < 0x10000u) || cp > 0x10FFFFu ||
        (cp >= 0xD800u && cp <= 0xDFFFu)) return 0;
    *out = cp;
    return 1;
}

static QwStatus qw_xps_append_segment(QgrGlyphSegment **segments,
                                      size_t *count, size_t *capacity,
                                      uint32_t verb, double x0, double y0,
                                      double x1, double y1, double x2, double y2) {
    QgrGlyphSegment *grown;
    if (*count == *capacity) {
        size_t next = *capacity == 0u ? 32u : *capacity * 2u;
        grown = (QgrGlyphSegment *)realloc(*segments, next * sizeof(*grown));
        if (grown == NULL) return QW_STATUS_ERR_OUT_OF_MEMORY;
        *segments = grown;
        *capacity = next;
    }
    memset(&(*segments)[*count], 0, sizeof(**segments));
    (*segments)[*count].verb = verb;
    (*segments)[*count].xy[0] = x0;
    (*segments)[*count].xy[1] = y0;
    (*segments)[*count].xy[2] = x1;
    (*segments)[*count].xy[3] = y1;
    (*segments)[*count].xy[4] = x2;
    (*segments)[*count].xy[5] = y2;
    ++*count;
    return QW_STATUS_OK;
}

/* Converts TrueType points to em-normalized Graphics contour verbs. */
static QwStatus qw_xps_append_outline(const QwfOutline *outline, double inv_upem,
                                      QgrGlyphSegment **segments,
                                      size_t *segment_count, size_t *segment_capacity,
                                      size_t *out_first, size_t *out_count) {
    size_t first_point = 0u, contour;
    *out_first = *segment_count;
    for (contour = 0u; contour < outline->contour_count; ++contour) {
        size_t last = outline->contour_end[contour];
        size_t start, end, index;
        double sx, sy, px = 0.0, py = 0.0;
        int pending = 0;
        QwStatus status = QW_STATUS_OK;
        if (last >= outline->count) break;
        start = first_point;
        end = last + 1u;
        if (outline->on_curve[first_point]) {
            sx = outline->x[first_point] * inv_upem;
            sy = outline->y[first_point] * inv_upem;
            ++start;
        } else if (outline->on_curve[last]) {
            sx = outline->x[last] * inv_upem;
            sy = outline->y[last] * inv_upem;
            --end;
        } else {
            sx = ((outline->x[last] + outline->x[first_point]) * 0.5) * inv_upem;
            sy = ((outline->y[last] + outline->y[first_point]) * 0.5) * inv_upem;
        }
        status = qw_xps_append_segment(segments, segment_count, segment_capacity,
                                       QGR_GLYPH_MOVE, sx, sy, 0.0, 0.0, 0.0, 0.0);
        if (status != QW_STATUS_OK) return status;
        for (index = start; index < end; ++index) {
            double x = outline->x[index] * inv_upem;
            double y = outline->y[index] * inv_upem;
            if (outline->on_curve[index]) {
                if (pending) {
                    status = qw_xps_append_segment(segments, segment_count,
                        segment_capacity, QGR_GLYPH_QUAD, px * inv_upem,
                        py * inv_upem, x, y, 0.0, 0.0);
                    pending = 0;
                } else {
                    status = qw_xps_append_segment(segments, segment_count,
                        segment_capacity, QGR_GLYPH_LINE, x, y, 0.0, 0.0, 0.0, 0.0);
                }
            } else {
                if (pending) {
                    status = qw_xps_append_segment(segments, segment_count,
                        segment_capacity, QGR_GLYPH_QUAD, px * inv_upem,
                        py * inv_upem, ((px + outline->x[index]) * 0.5) * inv_upem,
                        ((py + outline->y[index]) * 0.5) * inv_upem, 0.0, 0.0);
                    if (status != QW_STATUS_OK) return status;
                }
                pending = 1;
                px = outline->x[index];
                py = outline->y[index];
                status = QW_STATUS_OK;
            }
            if (status != QW_STATUS_OK) return status;
        }
        if (pending) {
            status = qw_xps_append_segment(segments, segment_count,
                segment_capacity, QGR_GLYPH_QUAD, px * inv_upem, py * inv_upem,
                sx, sy, 0.0, 0.0);
            if (status != QW_STATUS_OK) return status;
        }
        status = qw_xps_append_segment(segments, segment_count, segment_capacity,
                                       QGR_GLYPH_CLOSE, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
        if (status != QW_STATUS_OK) return status;
        first_point = last + 1u;
    }
    *out_count = *segment_count - *out_first;
    return *out_count == 0u ? QW_STATUS_ERR_UNSUPPORTED : QW_STATUS_OK;
}

static QwStatus qw_xps_emit_glyphs(QwXpsProjector *p, QwirObjectId object) {
    double x, y, size, r, g, b, alpha;
    QwirValue text, font_uri, media_value, data_value;
    QwirValue font_ref = {0};
    QwXpsClip clip;
    QwStatus status;
    QgrGlyphSegment *segments = NULL;
    QgrPlacedGlyph *glyphs = NULL;
    size_t segment_count = 0u, segment_capacity = 0u;
    size_t glyph_count = 0u, glyph_capacity = 0u;
    size_t pos = 0u, scalar_index = 0u;
    int outline_failed = 0;
    uint32_t scalar;
    double pen_x;
    const uint8_t *font_data;
    size_t font_size;
    uint16_t upem;
    uint64_t font_identity = UINT64_C(1469598103934665603);
    QgrMatrix identity = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};

    if (!qw_xps_get_length(p, object, "x", &x) ||
        !qw_xps_get_length(p, object, "y", &y) ||
        !qw_xps_get_length(p, object, "font_size", &size) || size <= 0.0 ||
        !qw_xps_get_float(p, object, "r", &r) ||
        !qw_xps_get_float(p, object, "g", &g) ||
        !qw_xps_get_float(p, object, "b", &b) ||
        !qw_xps_get_float(p, object, "alpha", &alpha) ||
        r < 0.0 || r > 1.0 || g < 0.0 || g > 1.0 || b < 0.0 || b > 1.0 ||
        alpha < 0.0 || alpha > 1.0 ||
        !qw_xps_prop(p, object, "text", QWIR_VALUE_STRING, &text) ||
        !qw_xps_prop(p, object, "font_uri", QWIR_VALUE_STRING, &font_uri)) {
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_xps_read_clip(p, object, &clip);
    if (status != QW_STATUS_OK) return status;
    (void)font_uri;
    {
        QwirStatus qs = qwir_snapshot_get_property(p->snapshot, object, "font", &font_ref);
        if (qs == QWIR_E_NOT_FOUND ||
            (qs == QWIR_OK && (font_ref.kind != QWIR_VALUE_OBJECT_REF ||
                               font_ref.type != p->ids->font))) {
            return qw_xps_warn_glyph(p,
                "Glyphs has no embedded plain TrueType font; text/position retained, run not projected");
        }
        if (qs != QWIR_OK) return QW_STATUS_ERR_FORMAT;
    }
    if (!qw_xps_prop(p, font_ref.as.object, "media_type", QWIR_VALUE_STRING, &media_value) ||
        !qw_xps_prop(p, font_ref.as.object, "data", QWIR_VALUE_BYTES, &data_value) ||
        data_value.as.bytes.data == NULL || data_value.as.bytes.size == 0u ||
        media_value.as.string.data == NULL ||
        media_value.as.string.size != 8u ||
        memcmp(media_value.as.string.data, "font/ttf", 8u) != 0) {
        return qw_xps_warn_glyph(p, "embedded Font resource is not plain TrueType data; run not projected");
    }
    font_data = data_value.as.bytes.data;
    font_size = data_value.as.bytes.size;
    upem = qwf_truetype_units_per_em(font_data, font_size);
    if (upem == 0u) {
        return qw_xps_warn_glyph(p, "embedded TrueType units-per-em unavailable; run not projected");
    }
    pen_x = x;
    while (pos < text.as.string.size) {
        uint32_t gid, advance;
        if (!qw_xps_utf8_next((const uint8_t *)text.as.string.data,
                              text.as.string.size, &pos, &scalar)) {
            status = QW_STATUS_ERR_FORMAT;
            goto done;
        }
        gid = qwf_truetype_gid_for_code(font_data, font_size, scalar);
        if (gid == 0u) {
            char detail[160];
            snprintf(detail, sizeof(detail),
                     "embedded font has no mapping for U+%04lX at scalar %zu; glyph run not projected",
                     (unsigned long)scalar, scalar_index);
            status = qw_xps_warn_glyph(p, detail);
            goto done;
        }
        advance = qwf_truetype_advance_1000(font_data, font_size, gid);
        {
            QwfOutline outline;
            size_t first, count;
            memset(&outline, 0, sizeof(outline));
            if (!qwf_truetype_outline(font_data, font_size, gid, &outline)) {
                outline_failed = 1;
            } else if (outline.contour_count > 0u && outline.count > 0u) {
                QwStatus appended = qw_xps_append_outline(
                    &outline, 1.0 / (double)upem, &segments, &segment_count,
                    &segment_capacity, &first, &count);
                if (appended == QW_STATUS_OK) {
                    if (glyph_count == glyph_capacity) {
                        size_t grown_capacity = glyph_capacity == 0u ? 8u : glyph_capacity * 2u;
                        QgrPlacedGlyph *grown = (QgrPlacedGlyph *)realloc(
                            glyphs, grown_capacity * sizeof(*grown));
                        if (grown == NULL) {
                            qwf_outline_free(&outline);
                            status = QW_STATUS_ERR_OUT_OF_MEMORY;
                            goto done;
                        }
                        glyphs = grown;
                        glyph_capacity = grown_capacity;
                    }
                    memset(&glyphs[glyph_count], 0, sizeof(glyphs[glyph_count]));
                    glyphs[glyph_count].glyph_id = gid;
                    glyphs[glyph_count].cluster = scalar_index;
                    glyphs[glyph_count].first_segment = first;
                    glyphs[glyph_count].segment_count = count;
                    glyphs[glyph_count].placement.a = size;
                    glyphs[glyph_count].placement.d = size;
                    glyphs[glyph_count].placement.e = pen_x;
                    glyphs[glyph_count].placement.f = p->page_height - y;
                    glyphs[glyph_count].advance_1000 = advance;
                    ++glyph_count;
                } else if (appended == QW_STATUS_ERR_OUT_OF_MEMORY) {
                    qwf_outline_free(&outline);
                    status = appended;
                    goto done;
                } else outline_failed = 1;
            }
            qwf_outline_free(&outline);
        }
        pen_x += ((double)advance / 1000.0) * size;
        ++scalar_index;
    }
    if (outline_failed) {
        status = qw_xps_warn_glyph(p,
            "embedded font outlines could not be decoded; glyph run not projected");
        goto done;
    }
    if (glyph_count == 0u) {
        status = qw_xps_warn_glyph(p, "embedded font maps no drawable outlines for this text; run not projected");
        goto done;
    }
    {
        size_t i;
        for (i = 0u; i < font_size; ++i) {
            font_identity ^= font_data[i];
            font_identity *= UINT64_C(1099511628211);
        }
    }
    status = qw_xps_begin_clip(p, &clip);
    if (status != QW_STATUS_OK) goto done;
    status = qw_xps_step(qgr_display_list_set_transform(p->list, &identity));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_fill_color(p->list, r, g, b));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_fill_alpha(p->list, alpha));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_set_blend_mode(p->list, QGR_BLEND_NORMAL));
    if (status == QW_STATUS_OK)
        status = qw_xps_step(qgr_display_list_draw_glyphs_with_font(
            p->list, segments, segment_count, glyphs, glyph_count,
            QGR_TEXT_FILL, 0u, font_size, font_identity));
    if (status == QW_STATUS_OK) status = qw_xps_end_clip(p, &clip);
    if (status == QW_STATUS_OK) ++p->commands_emitted;

done:
    free(segments);
    free(glyphs);
    return status;
}

static QwStatus qw_xps_report_stored_issues(QwXpsProjector *p,
                                            QwirObjectId page) {
    uint32_t index, total;
    if (p->report == NULL || p->ids->issue == QWIR_TYPE_ID_NONE) return QW_STATUS_OK;
    total = qwir_snapshot_object_count(p->snapshot);
    for (index = 0u; index < total; ++index) {
        QwirObjectInfo info;
        QwirObjectId target;
        QwirValue code = {0}, detail = {0}, part = {0};
        QwStatus warned;
        if (qwir_snapshot_object_at(p->snapshot, index, &info) != QWIR_OK ||
            info.type != p->ids->issue) continue;
        if (!qw_xps_get_ref(p, info.id, "page", p->ids->page, &target) ||
            target != page) continue;
        if (!qw_xps_prop(p, info.id, "code", QWIR_VALUE_STRING, &code) ||
            !qw_xps_prop(p, info.id, "detail", QWIR_VALUE_STRING, &detail)) {
            return QW_STATUS_ERR_FORMAT;
        }
        (void)qw_xps_prop(p, info.id, "part", QWIR_VALUE_STRING, &part);
        warned = qw_report_add_warning(
            p->report,
            code.as.string.data != NULL ? code.as.string.data : "xps.issue",
            detail.as.string.data != NULL ? detail.as.string.data : "",
            part.kind == QWIR_VALUE_STRING && part.as.string.data != NULL
                ? part.as.string.data : p->page_source);
        if (warned == QW_STATUS_ERR_OUT_OF_MEMORY) return QW_STATUS_ERR_OUT_OF_MEMORY;
        if (warned != QW_STATUS_OK) return warned;
    }
    return QW_STATUS_OK;
}

QwStatus qwir_xps_page_to_graphics(const QwirSnapshot *snapshot,
                                    const QwirXpsDialectIds *ids,
                                    uint32_t page_index,
                                    QgrDisplayList **out_graphics,
                                    QwReport *report) {
    QwXpsProjector p;
    QwXpsProjectedDraw *draws = NULL;
    size_t draw_count = 0u, draw_capacity = 0u;
    QwXpsProjectedImage *images = NULL;
    size_t image_count = 0u, image_capacity = 0u;
    QwirObjectId page = QWIR_OBJECT_ID_NONE;
    QwirValue present_value;
    double page_width = 0.0;
    uint32_t object_count, index;
    size_t i;
    QwStatus status = QW_STATUS_ERR_FORMAT;

    if (out_graphics == NULL) return QW_STATUS_ERR_INVALID_ARGUMENT;
    *out_graphics = NULL;
    if (snapshot == NULL || ids == NULL ||
        ids->page == QWIR_TYPE_ID_NONE || ids->image == QWIR_TYPE_ID_NONE ||
        ids->font == QWIR_TYPE_ID_NONE ||
        ids->rect_fill == QWIR_TYPE_ID_NONE || ids->image_draw == QWIR_TYPE_ID_NONE ||
        ids->glyph_draw == QWIR_TYPE_ID_NONE || ids->issue == QWIR_TYPE_ID_NONE) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&p, 0, sizeof(p));
    p.snapshot = snapshot;
    p.ids = ids;
    p.report = report;
    object_count = qwir_snapshot_object_count(snapshot);
    for (index = 0u; index < object_count; ++index) {
        QwirObjectInfo info;
        int64_t order;
        if (qwir_snapshot_object_at(snapshot, index, &info) != QWIR_OK) continue;
        if (info.type != ids->page) continue;
        if (!qw_xps_get_order(&p, info.id, &order)) continue;
        if (order == (int64_t)page_index) {
            page = info.id;
            break;
        }
    }
    if (page == QWIR_OBJECT_ID_NONE) return QW_STATUS_ERR_FORMAT;
    if (!qw_xps_prop(&p, page, "present", QWIR_VALUE_BOOL, &present_value) ||
        !present_value.as.boolean ||
        !qw_xps_get_length(&p, page, "width", &page_width) ||
        !qw_xps_get_length(&p, page, "height", &p.page_height) ||
        page_width <= 0.0 || p.page_height <= 0.0) {
        return QW_STATUS_ERR_FORMAT;
    }
    {
        QwirValue source;
        if (qw_xps_prop(&p, page, "source", QWIR_VALUE_STRING, &source) &&
            source.as.string.data != NULL) {
            /* Session local: snapshot property storage outlives projection. */
            p.page_source = source.as.string.data;
        }
    }
    status = qw_xps_report_stored_issues(&p, page);
    if (status != QW_STATUS_OK) return status;
    for (index = 0u; index < object_count; ++index) {
        QwirObjectInfo info;
        int kind = 0;
        int64_t order;
        QwirObjectId target_page;
        if (qwir_snapshot_object_at(snapshot, index, &info) != QWIR_OK) continue;
        if (info.type == ids->rect_fill) kind = QW_XPS_DRAW_RECT;
        else if (info.type == ids->image_draw) kind = QW_XPS_DRAW_IMAGE;
        else if (info.type == ids->glyph_draw) kind = QW_XPS_DRAW_GLYPH;
        else continue;
        if (!qw_xps_get_ref(&p, info.id, "page", ids->page, &target_page)) {
            status = QW_STATUS_ERR_FORMAT;
            goto cleanup;
        }
        if (target_page != page) continue;
        if (!qw_xps_get_order(&p, info.id, &order)) {
            status = QW_STATUS_ERR_FORMAT;
            goto cleanup;
        }
        if (draw_count == draw_capacity) {
            size_t grown_capacity = draw_capacity == 0u ? 16u : draw_capacity * 2u;
            QwXpsProjectedDraw *grown = (QwXpsProjectedDraw *)realloc(
                draws, grown_capacity * sizeof(*grown));
            if (grown == NULL) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                goto cleanup;
            }
            draws = grown;
            draw_capacity = grown_capacity;
        }
        draws[draw_count].kind = kind;
        draws[draw_count].order = order;
        draws[draw_count].object = info.id;
        ++draw_count;
    }
    if (draw_count > 1u) qsort(draws, draw_count, sizeof(*draws), qw_xps_draw_compare);
    for (i = 1u; i < draw_count; ++i) {
        if (draws[i - 1u].order == draws[i].order) {
            status = QW_STATUS_ERR_FORMAT;
            goto cleanup;
        }
    }
    p.list = qgr_display_list_create();
    if (p.list == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    for (i = 0; i < draw_count; ++i) {
        if (draws[i].kind == QW_XPS_DRAW_RECT) {
            status = qw_xps_emit_rect(&p, draws[i].object);
        } else if (draws[i].kind == QW_XPS_DRAW_IMAGE) {
            status = qw_xps_emit_image(&p, draws[i].object, &images,
                                       &image_count, &image_capacity);
        } else {
            status = qw_xps_emit_glyphs(&p, draws[i].object);
        }
        if (status != QW_STATUS_OK) goto cleanup;
    }
    status = qw_xps_from_qgr(qgr_display_list_finish(p.list));
    if (status != QW_STATUS_OK) goto cleanup;
    *out_graphics = p.list;
    p.list = NULL;
    status = QW_STATUS_OK;

cleanup:
    if (p.list != NULL) qgr_display_list_destroy(p.list);
    free(images);
    free(draws);
    return status;
}
