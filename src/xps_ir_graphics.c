/* M5 XPS QWIR -> Graphics projection. No PDF or SDK type is involved. */
#include "quirewise/xps/xps_ir.h"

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

static QwStatus qw_xps_skip_glyph(QwXpsProjector *p, QwirObjectId object) {
    double x, y, size, r, g, b, alpha;
    QwirValue text, font_uri;
    QwXpsClip clip;
    QwStatus status;
    if (!qw_xps_get_length(p, object, "x", &x) ||
        !qw_xps_get_length(p, object, "y", &y) ||
        !qw_xps_get_length(p, object, "font_size", &size) ||
        size <= 0.0 ||
        !qw_xps_get_float(p, object, "r", &r) ||
        !qw_xps_get_float(p, object, "g", &g) ||
        !qw_xps_get_float(p, object, "b", &b) ||
        !qw_xps_get_float(p, object, "alpha", &alpha) ||
        !qw_xps_prop(p, object, "text", QWIR_VALUE_STRING, &text) ||
        !qw_xps_prop(p, object, "font_uri", QWIR_VALUE_STRING, &font_uri)) {
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_xps_read_clip(p, object, &clip);
    if (status != QW_STATUS_OK) return status;
    (void)x; (void)y; (void)r; (void)g; (void)b; (void)alpha; (void)text; (void)font_uri;
    if (p->report != NULL) {
        QwStatus warned = qw_report_add_warning(
            p->report, "xps.glyphs_not_projected",
            "Glyphs text/position is retained in QWIR; no outline program is projected in this target",
            p->page_source != NULL ? p->page_source : "xps");
        if (warned == QW_STATUS_ERR_OUT_OF_MEMORY) return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    return QW_STATUS_OK;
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
            status = qw_xps_skip_glyph(&p, draws[i].object);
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
