/* M5 XPS -> QWIR importer: OPC order, units and diagnosable fixed-page subset. */
#include "quirewise/xps/xps_ir.h"

#include "quirewise/core/zip.h"
#include "quirewise/core/xml.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QW_XPS_DIP_TO_PT 0.75
#define QW_XPS_MAX_BRUSHES 256u

typedef struct QwXpsImageEntry {
    char *source;
    QwirObjectId object;
} QwXpsImageEntry;

typedef struct QwXpsBrushEntry {
    const char *key;
    const QwXmlNode *node;
} QwXpsBrushEntry;

typedef struct QwXpsTransform {
    double sx, sy, tx, ty;
    int has_clip;
    double clip_x, clip_y, clip_w, clip_h;
} QwXpsTransform;

typedef struct QwXpsImport {
    QwirContext *context;
    const QwirXpsDialectIds *ids;
    QwirTransaction *txn;
    QwReport *report;
    QwArena *zip_arena;
    QwZip *zip;
    QwXpsImageEntry *images;
    size_t image_count, image_capacity;
    QwXpsImageEntry *fonts;
    size_t font_count, font_capacity;
    unsigned page_serial, image_serial, rect_serial, image_draw_serial;
    unsigned font_serial, glyph_serial, issue_serial;
    int64_t next_order;
    char page_source[512];
    QwirObjectId page_object;
} QwXpsImport;

static const char *qw_xps_local_name(const QwXmlNode *node) {
    if (node == NULL || node->kind != QW_XML_ELEMENT) {
        return "";
    }
    return node->local != NULL ? node->local : "";
}

static const char *qw_xps_trim(const char *text) {
    if (text == NULL) {
        return "";
    }
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        ++text;
    }
    return text;
}

static int qw_xps_parse_doubles(const char *text, double *out, int count) {
    int i;
    if (text == NULL || out == NULL || count <= 0) {
        return 0;
    }
    for (i = 0; i < count; ++i) {
        char *end = NULL;
        double value;
        text = qw_xps_trim(text);
        if (*text == '\0' || *text == ',') {
            return 0;
        }
        value = strtod(text, &end);
        if (end == text || !isfinite(value)) {
            return 0;
        }
        out[i] = value;
        text = end;
        if (i + 1 < count) {
            text = qw_xps_trim(text);
            if (*text == ',') {
                ++text;
                text = qw_xps_trim(text);
                if (*text == '\0') {
                    return 0;
                }
            } else if (*text == '\0') {
                return 0;
            }
        }
    }
    text = qw_xps_trim(text);
    return *text == '\0';
}

static double qw_xps_attr_double(const QwXmlNode *node, const char *name,
                                 double fallback, int *present) {
    const char *attr = qw_xml_attr_any(node, name);
    double value[1];
    if (present != NULL) {
        *present = 0;
    }
    if (attr == NULL || !qw_xps_parse_doubles(attr, value, 1)) {
        return fallback;
    }
    if (present != NULL) {
        *present = 1;
    }
    return value[0];
}

static int qw_xps_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int qw_xps_parse_color(const char *text, double rgba[4]) {
    size_t length;
    size_t i;
    if (text == NULL || rgba == NULL) {
        return 0;
    }
    text = qw_xps_trim(text);
    if (strcmp(text, "Black") == 0) {
        rgba[0] = rgba[1] = rgba[2] = 0.0;
        rgba[3] = 1.0;
        return 1;
    }
    if (strcmp(text, "White") == 0) {
        rgba[0] = rgba[1] = rgba[2] = 1.0;
        rgba[3] = 1.0;
        return 1;
    }
    if (strcmp(text, "Red") == 0) {
        rgba[0] = 1.0; rgba[1] = 0.0; rgba[2] = 0.0; rgba[3] = 1.0;
        return 1;
    }
    if (strcmp(text, "Green") == 0) {
        rgba[0] = 0.0; rgba[1] = 0.502; rgba[2] = 0.0; rgba[3] = 1.0;
        return 1;
    }
    if (strcmp(text, "Blue") == 0) {
        rgba[0] = 0.0; rgba[1] = 0.0; rgba[2] = 1.0; rgba[3] = 1.0;
        return 1;
    }
    if (strcmp(text, "Transparent") == 0) {
        rgba[0] = rgba[1] = rgba[2] = rgba[3] = 0.0;
        return 1;
    }
    if (text[0] != '#') {
        return 0;
    }
    length = strlen(text + 1);
    if (length != 3 && length != 4 && length != 6 && length != 8) {
        return 0;
    }
    for (i = 0; i < length; ++i) {
        if (qw_xps_hex_digit(text[1 + i]) < 0) {
            return 0;
        }
    }
    if (length == 3 || length == 4) {
        rgba[0] = (double)qw_xps_hex_digit(text[1]) / 15.0;
        rgba[1] = (double)qw_xps_hex_digit(text[2]) / 15.0;
        rgba[2] = (double)qw_xps_hex_digit(text[3]) / 15.0;
        rgba[3] = length == 4 ? (double)qw_xps_hex_digit(text[4]) / 15.0 : 1.0;
        return 1;
    }
    {
        const char *digits = text + 1;
        if (length == 8) {
            rgba[3] = (double)(qw_xps_hex_digit(digits[0]) * 16 +
                               qw_xps_hex_digit(digits[1])) / 255.0;
            digits += 2;
        } else {
            rgba[3] = 1.0;
        }
        rgba[0] = (double)(qw_xps_hex_digit(digits[0]) * 16 +
                           qw_xps_hex_digit(digits[1])) / 255.0;
        rgba[1] = (double)(qw_xps_hex_digit(digits[2]) * 16 +
                           qw_xps_hex_digit(digits[3])) / 255.0;
        rgba[2] = (double)(qw_xps_hex_digit(digits[4]) * 16 +
                           qw_xps_hex_digit(digits[5])) / 255.0;
    }
    return 1;
}

static int qw_xps_normalize_part(const char *base_part, const char *target,
                                 char *out, size_t capacity) {
    char combined[1024];
    char *segments[128];
    size_t segment_count = 0u;
    size_t used = 0u;
    const char *p;
    if (target == NULL || target[0] == '\0' || out == NULL || capacity == 0u) {
        return 0;
    }
    target = qw_xps_trim(target);
    if (target[0] == '/') {
        if (strlen(target) >= sizeof(combined)) return 0;
        memcpy(combined, target, strlen(target) + 1u);
    } else {
        const char *slash;
        size_t base_length = 0u;
        if (base_part != NULL && base_part[0] != '\0') {
            slash = strrchr(base_part, '/');
            if (slash != NULL) base_length = (size_t)(slash - base_part + 1);
            if (base_length + strlen(target) + 1u > sizeof(combined)) return 0;
            memcpy(combined, base_part, base_length);
            memcpy(combined + base_length, target, strlen(target) + 1u);
        } else {
            if (strlen(target) + 1u > sizeof(combined)) return 0;
            memcpy(combined, target, strlen(target) + 1u);
        }
    }
    if (combined[0] == '\0') return 0;
    p = combined;
    while (*p != '\0') {
        const char *start;
        size_t length;
        while (*p == '/') ++p;
        if (*p == '\0') break;
        start = p;
        while (*p != '\0' && *p != '/') {
            if (*p == '\\') return 0;
            ++p;
        }
        length = (size_t)(p - start);
        if (length == 1u && start[0] == '.') continue;
        if (length == 2u && start[0] == '.' && start[1] == '.') {
            if (segment_count == 0u) return 0;
            used -= (size_t)(segments[segment_count - 1u] - out);
            --segment_count;
            continue;
        }
        if (segment_count >= sizeof(segments) / sizeof(segments[0])) return 0;
        if (used != 0u) {
            if (used + 1u >= capacity) return 0;
            out[used++] = '/';
        }
        if (used + length >= capacity) return 0;
        segments[segment_count++] = out + used;
        memcpy(out + used, start, length);
        used += length;
    }
    if (used == 0u) {
        if (capacity < 1u) return 0;
        out[0] = '\0';
        return 0;
    }
    out[used] = '\0';
    return 1;
}

static int qw_xps_brush_key(const char *value, char *out, size_t capacity) {
    const char *p;
    size_t length;
    if (value == NULL) return 0;
    p = qw_xps_trim(value);
    if (strncmp(p, "{StaticResource", 15) != 0) return 0;
    p += 15;
    while (*p == ' ' || *p == '\t') ++p;
    value = p;
    length = 0u;
    while (value[length] != '\0' && value[length] != '}' &&
           value[length] != ' ' && value[length] != '\t') {
        ++length;
    }
    if (length == 0u || length >= capacity) return 0;
    memcpy(out, value, length);
    out[length] = '\0';
    p = value + length;
    while (*p == ' ' || *p == '\t') ++p;
    return *p == '}';
}

static const QwXmlNode *qw_xps_child_element(const QwXmlNode *node) {
    size_t i;
    if (node == NULL) return NULL;
    for (i = 0; i < node->child_count; ++i) {
        if (node->children[i]->kind == QW_XML_ELEMENT) {
            return node->children[i];
        }
    }
    return NULL;
}

static const QwXmlNode *qw_xps_find_child(const QwXmlNode *node, const char *local) {
    size_t i;
    if (node == NULL) return NULL;
    for (i = 0; i < node->child_count; ++i) {
        const QwXmlNode *child = node->children[i];
        if (child->kind == QW_XML_ELEMENT &&
            strcmp(qw_xps_local_name(child), local) == 0) {
            return child;
        }
    }
    return NULL;
}

static QwirStatus qw_xps_assign(QwXpsImport *imp, QwirObjectId object,
                                const char *key, QwirValue value) {
    return qwir_txn_set_property(imp->txn, object, key, &value);
}

static QwirStatus qw_xps_add_object(QwXpsImport *imp, QwirTypeId type,
                                    const char *prefix, unsigned *serial,
                                    QwirObjectId *out) {
    char symbol[64];
    ++*serial;
    (void)snprintf(symbol, sizeof(symbol), "%s-%u", prefix, *serial);
    return qwir_txn_add_object(imp->txn, type, QWIR_XPS_HOST_MODULE, symbol, out);
}

static QwirStatus qw_xps_issue(QwXpsImport *imp, const char *code,
                               const char *detail, const char *part) {
    QwirObjectId issue;
    QwirStatus status;
    status = qw_xps_add_object(imp, imp->ids->issue, "issue",
                               &imp->issue_serial, &issue);
    if (status != QWIR_OK) return status;
    status = qw_xps_assign(imp, issue, "page",
        qwir_value_object_ref(imp->ids->page, imp->page_object));
    if (status == QWIR_OK) status = qw_xps_assign(imp, issue, "order",
        qwir_value_int((int64_t)imp->next_order));
    if (status == QWIR_OK) status = qw_xps_assign(imp, issue, "code",
        qwir_value_string(code, strlen(code)));
    if (status == QWIR_OK) status = qw_xps_assign(imp, issue, "detail",
        qwir_value_string(detail, strlen(detail)));
    if (status == QWIR_OK) status = qw_xps_assign(imp, issue, "part",
        qwir_value_string(part != NULL ? part : "", part != NULL ? strlen(part) : 0u));
    if (status == QWIR_OK) status = qw_xps_assign(imp, issue, "severity",
        qwir_value_string("warning", 7u));
    if (status != QWIR_OK) return status;
    if (imp->report != NULL) {
        QwStatus reported = qw_report_add_warning(imp->report, code, detail,
            part != NULL && part[0] != '\0' ? part : imp->page_source);
        if (reported == QW_STATUS_ERR_OUT_OF_MEMORY) return QWIR_E_NOMEM;
        if (reported != QW_STATUS_OK) return QWIR_E_INVALID_ARGUMENT;
    }
    return QWIR_OK;
}

static QwirStatus qw_xps_set_color(QwXpsImport *imp, QwirObjectId object,
                                   const double rgba[4]) {
    QwirStatus status = qw_xps_assign(imp, object, "r", qwir_value_float(rgba[0]));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "g", qwir_value_float(rgba[1]));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "b", qwir_value_float(rgba[2]));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "alpha", qwir_value_float(rgba[3]));
    return status;
}

static QwXpsTransform qw_xps_identity(void) {
    QwXpsTransform t;
    memset(&t, 0, sizeof(t));
    t.sx = 1.0;
    t.sy = 1.0;
    return t;
}

static int qw_xps_transform_parse(const char *text, QwXpsTransform *out) {
    double values[6];
    QwXpsTransform result = qw_xps_identity();
    if (text == NULL) {
        *out = result;
        return 1;
    }
    text = qw_xps_trim(text);
    if (*text == '\0') {
        *out = result;
        return 1;
    }
    if (qw_xps_parse_doubles(text, values, 6)) {
        if (values[1] != 0.0 || values[2] != 0.0 ||
            values[0] <= 0.0 || values[3] <= 0.0) {
            return 0;
        }
        result.sx = values[0];
        result.sy = values[3];
        result.tx = values[4];
        result.ty = values[5];
        *out = result;
        return 1;
    }
    while (*text != '\0') {
        double args[2] = {0.0, 0.0};
        int count = 0;
        int translate = 0;
        double sx = 1.0, sy = 1.0, tx = 0.0, ty = 0.0;
        if (strncmp(text, "translate(", 10) == 0) {
            translate = 1;
            text += 10;
        } else if (strncmp(text, "scale(", 6) == 0) {
            text += 6;
        } else {
            return 0;
        }
        while (count < 2) {
            char *end = NULL;
            text = qw_xps_trim(text);
            if (*text == ')') break;
            args[count] = strtod(text, &end);
            if (end == text || !isfinite(args[count])) return 0;
            ++count;
            text = end;
            text = qw_xps_trim(text);
            if (*text == ',') ++text;
        }
        text = qw_xps_trim(text);
        if (*text != ')' || count == 0) return 0;
        ++text;
        if (translate) {
            tx = args[0];
            ty = count > 1 ? args[1] : 0.0;
        } else {
            if (args[0] <= 0.0) return 0;
            sx = args[0];
            sy = count > 1 ? args[1] : args[0];
            if (sy <= 0.0) return 0;
        }
        {
            double nsx = result.sx * sx;
            double nsy = result.sy * sy;
            double ntx = result.sx * tx + result.tx;
            double nty = result.sy * ty + result.ty;
            result.sx = nsx;
            result.sy = nsy;
            result.tx = ntx;
            result.ty = nty;
        }
        text = qw_xps_trim(text);
    }
    *out = result;
    return 1;
}

static QwXpsTransform qw_xps_transform_compose(const QwXpsTransform *parent,
                                               const QwXpsTransform *child) {
    QwXpsTransform out = qw_xps_identity();
    out.sx = parent->sx * child->sx;
    out.sy = parent->sy * child->sy;
    out.tx = parent->sx * child->tx + parent->tx;
    out.ty = parent->sy * child->ty + parent->ty;
    out.has_clip = parent->has_clip;
    out.clip_x = parent->clip_x;
    out.clip_y = parent->clip_y;
    out.clip_w = parent->clip_w;
    out.clip_h = parent->clip_h;
    return out;
}

static void qw_xps_rect_apply(const QwXpsTransform *t, double rect[4]) {
    rect[0] = t->sx * rect[0] + t->tx;
    rect[1] = t->sy * rect[1] + t->ty;
    rect[2] *= t->sx;
    rect[3] *= t->sy;
}

static int qw_xps_rect_intersect(const double a[4], const double b[4],
                                 double out[4]) {
    double left = a[0] > b[0] ? a[0] : b[0];
    double top = a[1] > b[1] ? a[1] : b[1];
    double ar = a[0] + a[2], br = b[0] + b[2];
    double ab = a[1] + a[3], bb = b[1] + b[3];
    double right = ar < br ? ar : br;
    double bottom = ab < bb ? ab : bb;
    if (right <= left || bottom <= top) return 0;
    out[0] = left;
    out[1] = top;
    out[2] = right - left;
    out[3] = bottom - top;
    return 1;
}

/* Returns 1 with *out composed when the element's transform is supported.
 * Returns 0 after recording the failure in *status (OK means diagnosed skip). */
static int qw_xps_element_transform(QwXpsImport *imp,
                                    const QwXpsTransform *parent,
                                    const QwXmlNode *node,
                                    const char *name,
                                    QwXpsTransform *out,
                                    QwirStatus *status) {
    QwXpsTransform local;
    const char *attr = qw_xml_attr_any(node, "RenderTransform");
    if (attr == NULL) {
        char property[64];
        (void)snprintf(property, sizeof(property), "%s.RenderTransform", name);
        {
            const QwXmlNode *prop = qw_xps_find_child(node, property);
            const QwXmlNode *matrix = prop != NULL ? qw_xps_child_element(prop) : NULL;
            if (matrix != NULL && strcmp(qw_xps_local_name(matrix), "MatrixTransform") == 0) {
                attr = qw_xml_attr_any(matrix, "Matrix");
            }
        }
    }
    if (!qw_xps_transform_parse(attr, &local)) {
        char detail[160];
        (void)snprintf(detail, sizeof(detail),
                       "%s RenderTransform is not an axis-aligned positive scale/translate",
                       name);
        *status = qw_xps_issue(imp, "xps.transform_unsupported", detail, imp->page_source);
        return 0;
    }
    *out = qw_xps_transform_compose(parent, &local);
    return 1;
}

static const QwXmlNode *qw_xps_lookup_brush(const QwXpsBrushEntry *brushes,
                                            size_t count, const char *key) {
    size_t i;
    for (i = 0; i < count; ++i) {
        if (strcmp(brushes[i].key, key) == 0) return brushes[i].node;
    }
    return NULL;
}

static const char *qw_xps_media_type(const char *source) {
    const char *dot = strrchr(source, '.');
    if (dot == NULL) return "application/octet-stream";
    if (strcmp(dot, ".png") == 0) return "image/png";
    if (strcmp(dot, ".jpg") == 0 || strcmp(dot, ".jpeg") == 0) return "image/jpeg";
    if (strcmp(dot, ".tif") == 0 || strcmp(dot, ".tiff") == 0) return "image/tiff";
    if (strcmp(dot, ".wdp") == 0) return "image/vnd.ms-photo";
    return "application/octet-stream";
}

static QwirStatus qw_xps_get_image(QwXpsImport *imp, const char *source,
                                   QwirObjectId *out_image, int *found) {
    size_t i;
    QwBuffer data;
    const QwZipEntry *entry;
    QwError error;
    QwStatus host;
    QwirStatus status;
    QwirObjectId object;
    char detail[640];
    *found = 0;
    for (i = 0; i < imp->image_count; ++i) {
        if (strcmp(imp->images[i].source, source) == 0) {
            *out_image = imp->images[i].object;
            *found = 1;
            return QWIR_OK;
        }
    }
    entry = qw_zip_find(imp->zip, source);
    if (entry == NULL) {
        (void)snprintf(detail, sizeof(detail), "ImageSource part is missing: %s", source);
        return qw_xps_issue(imp, "xps.image_missing", detail, source);
    }
    qw_buffer_init(&data);
    qw_error_clear(&error);
    host = qw_zip_read(imp->zip, entry, &data, &error);
    if (host != QW_STATUS_OK || data.size == 0u) {
        qw_buffer_free(&data);
        (void)snprintf(detail, sizeof(detail), "ImageSource part cannot be read: %s", source);
        return qw_xps_issue(imp, "xps.image_unreadable", detail, source);
    }
    status = qw_xps_add_object(imp, imp->ids->image, "image",
                               &imp->image_serial, &object);
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "media_type",
        qwir_value_string(qw_xps_media_type(source), strlen(qw_xps_media_type(source))));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "data",
        qwir_value_bytes(data.data, data.size));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "source",
        qwir_value_string(source, strlen(source)));
    qw_buffer_free(&data);
    if (status != QWIR_OK) return status;
    if (imp->image_count == imp->image_capacity) {
        size_t capacity = imp->image_capacity == 0u ? 8u : imp->image_capacity * 2u;
        QwXpsImageEntry *grown = (QwXpsImageEntry *)realloc(
            imp->images, capacity * sizeof(*grown));
        if (grown == NULL) return QWIR_E_NOMEM;
        imp->images = grown;
        imp->image_capacity = capacity;
    }
    imp->images[imp->image_count].source = (char *)malloc(strlen(source) + 1u);
    if (imp->images[imp->image_count].source == NULL) return QWIR_E_NOMEM;
    memcpy(imp->images[imp->image_count].source, source, strlen(source) + 1u);
    imp->images[imp->image_count].object = object;
    ++imp->image_count;
    *out_image = object;
    *found = 1;
    return QWIR_OK;
}

static QwirStatus qw_xps_get_font(QwXpsImport *imp, const char *source,
                                  QwirObjectId *out_font, int *found) {
    size_t i;
    QwBuffer data;
    const QwZipEntry *entry;
    QwError error;
    QwStatus host;
    QwirStatus status;
    QwirObjectId object;
    char detail[640];
    *found = 0;
    for (i = 0; i < imp->font_count; ++i) {
        if (strcmp(imp->fonts[i].source, source) == 0) {
            *out_font = imp->fonts[i].object;
            *found = 1;
            return QWIR_OK;
        }
    }
    entry = qw_zip_find(imp->zip, source);
    if (entry == NULL) {
        (void)snprintf(detail, sizeof(detail), "embedded FontUri part is missing: %s", source);
        return qw_xps_issue(imp, "xps.font_missing", detail, source);
    }
    qw_buffer_init(&data);
    qw_error_clear(&error);
    host = qw_zip_read(imp->zip, entry, &data, &error);
    if (host != QW_STATUS_OK || data.size == 0u) {
        qw_buffer_free(&data);
        (void)snprintf(detail, sizeof(detail), "embedded FontUri part cannot be read: %s", source);
        return qw_xps_issue(imp, "xps.font_unreadable", detail, source);
    }
    status = qw_xps_add_object(imp, imp->ids->font, "font",
                               &imp->font_serial, &object);
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "media_type",
        qwir_value_string("font/ttf", 8u));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "data",
        qwir_value_bytes(data.data, data.size));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "source",
        qwir_value_string(source, strlen(source)));
    qw_buffer_free(&data);
    if (status != QWIR_OK) return status;
    if (imp->font_count == imp->font_capacity) {
        size_t capacity = imp->font_capacity == 0u ? 4u : imp->font_capacity * 2u;
        QwXpsImageEntry *grown = (QwXpsImageEntry *)realloc(
            imp->fonts, capacity * sizeof(*grown));
        if (grown == NULL) return QWIR_E_NOMEM;
        imp->fonts = grown;
        imp->font_capacity = capacity;
    }
    imp->fonts[imp->font_count].source = (char *)malloc(strlen(source) + 1u);
    if (imp->fonts[imp->font_count].source == NULL) return QWIR_E_NOMEM;
    memcpy(imp->fonts[imp->font_count].source, source, strlen(source) + 1u);
    imp->fonts[imp->font_count].object = object;
    ++imp->font_count;
    *out_font = object;
    *found = 1;
    return QWIR_OK;
}

static int qw_xps_path_rect(const QwXmlNode *path, double rect[4]) {
    const QwXmlNode *data = qw_xps_find_child(path, "Path.Data");
    const QwXmlNode *geometry;
    const QwXmlNode *figure;
    double points[32][2];
    size_t count = 0u;
    size_t i;
    double start[2];
    const char *start_text;
    if (data == NULL) return 0;
    geometry = qw_xps_child_element(data);
    if (geometry == NULL || strcmp(qw_xps_local_name(geometry), "PathGeometry") != 0) {
        return 0;
    }
    figure = qw_xps_find_child(geometry, "PathFigure");
    if (figure == NULL) return 0;
    start_text = qw_xml_attr_any(figure, "StartPoint");
    if (start_text == NULL) {
        const QwXmlNode *start_node = qw_xps_find_child(figure, "StartPoint");
        if (start_node != NULL) {
            if (start_node->child_count > 0u &&
                start_node->children[0]->kind == QW_XML_TEXT) {
                start_text = start_node->children[0]->text;
            } else {
                start_text = start_node->text;
            }
        }
    }
    if (!qw_xps_parse_doubles(start_text, start, 2)) return 0;
    points[count][0] = start[0];
    points[count][1] = start[1];
    ++count;
    for (i = 0; i < figure->child_count; ++i) {
        const QwXmlNode *child = figure->children[i];
        const char *name;
        if (child->kind != QW_XML_ELEMENT) continue;
        name = qw_xps_local_name(child);
        if (strcmp(name, "LineSegment") == 0) {
            const char *point = qw_xml_attr_any(child, "Point");
            if (point == NULL) {
                const QwXmlNode *point_node = qw_xps_find_child(child, "Point");
                if (point_node != NULL) {
                    if (point_node->child_count > 0u &&
                        point_node->children[0]->kind == QW_XML_TEXT) {
                        point = point_node->children[0]->text;
                    } else {
                        point = point_node->text;
                    }
                }
            }
            if (count >= 32u || !qw_xps_parse_doubles(point, points[count], 2)) return 0;
            ++count;
        } else if (strcmp(name, "PolyLineSegment") == 0) {
            /* Rejected explicitly as outside the frozen rectangle subset. */
            return 0;
        }
    }
    if (count < 4u) return 0;
    rect[0] = rect[2] = points[0][0];
    rect[1] = rect[3] = points[0][1];
    for (i = 1; i < count; ++i) {
        if (points[i][0] == points[0][0] && points[i][1] == points[0][1] &&
            i + 1u == count) {
            --count;
            continue;
        }
        if (points[i][0] < rect[0]) rect[0] = points[i][0];
        if (points[i][0] > rect[2]) rect[2] = points[i][0];
        if (points[i][1] < rect[1]) rect[1] = points[i][1];
        if (points[i][1] > rect[3]) rect[3] = points[i][1];
    }
    if (rect[2] <= rect[0] || rect[3] <= rect[1]) return 0;
    {
        int top_left = 0, top_right = 0, bottom_left = 0, bottom_right = 0;
        for (i = 0; i < count; ++i) {
            int at_x = points[i][0] == rect[0] || points[i][0] == rect[2];
            int at_y = points[i][1] == rect[1] || points[i][1] == rect[3];
            if (!at_x || !at_y) return 0;
            if (points[i][0] == rect[0] && points[i][1] == rect[1]) top_left = 1;
            if (points[i][0] == rect[2] && points[i][1] == rect[1]) top_right = 1;
            if (points[i][0] == rect[0] && points[i][1] == rect[3]) bottom_left = 1;
            if (points[i][0] == rect[2] && points[i][1] == rect[3]) bottom_right = 1;
        }
        if (!top_left || !top_right || !bottom_left || !bottom_right) return 0;
    }
    rect[2] -= rect[0];
    rect[3] -= rect[1];
    return 1;
}

/* clip is already in page-space points. */
static QwirStatus qw_xps_add_clip(QwXpsImport *imp, QwirObjectId object,
                                  const double clip[4]) {
    QwirStatus status = qw_xps_assign(imp, object, "clip_x",
                                      qwir_value_length(clip[0]));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "clip_y",
                                      qwir_value_length(clip[1]));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "clip_width",
                                      qwir_value_length(clip[2]));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "clip_height",
                                      qwir_value_length(clip[3]));
    return status;
}

enum {
    QW_XPS_FILL_SOLID = 1,
    QW_XPS_FILL_IMAGE = 2
};

typedef struct QwXpsFill {
    int kind;
    double rgba[4];
    const QwXmlNode *brush;
} QwXpsFill;

static int qw_xps_brush_opacity(const QwXmlNode *brush, double rgba[4]) {
    double opacity[1];
    const char *text = qw_xml_attr_any(brush, "Opacity");
    if (text == NULL) return 1;
    if (!qw_xps_parse_doubles(text, opacity, 1)) return 0;
    if (opacity[0] < 0.0) opacity[0] = 0.0;
    if (opacity[0] > 1.0) opacity[0] = 1.0;
    rgba[3] *= opacity[0];
    return 1;
}

static int qw_xps_resolve_fill(QwXpsImport *imp, const QwXmlNode *path,
                               const QwXpsBrushEntry *brushes, size_t brush_count,
                               QwXpsFill *fill, QwirStatus *status) {
    const QwXmlNode *prop = qw_xps_find_child(path, "Path.Fill");
    const QwXmlNode *brush = NULL;
    const char *attr;
    char detail[192];
    memset(fill, 0, sizeof(*fill));
    *status = QWIR_OK;
    if (prop != NULL) {
        brush = qw_xps_child_element(prop);
        if (brush == NULL) {
            *status = qw_xps_issue(imp, "xps.fill_unsupported",
                                   "Path.Fill is empty", imp->page_source);
            return 0;
        }
    } else {
        attr = qw_xml_attr_any(path, "Fill");
        if (attr == NULL || qw_xps_trim(attr)[0] == '\0') {
            const char *stroke = qw_xml_attr_any(path, "Stroke");
            (void)snprintf(detail, sizeof(detail), "%s",
                           stroke != NULL ? "stroked paths are outside the M5 subset"
                                          : "path has no supported fill");
            *status = qw_xps_issue(imp, "xps.path_paint_unsupported",
                                   detail, imp->page_source);
            return 0;
        }
        if (qw_xps_parse_color(attr, fill->rgba)) {
            fill->kind = QW_XPS_FILL_SOLID;
            return 1;
        }
        {
            char key[128];
            if (!qw_xps_brush_key(attr, key, sizeof(key))) {
                *status = qw_xps_issue(imp, "xps.fill_unsupported",
                                       "Fill attribute is not a color or StaticResource",
                                       imp->page_source);
                return 0;
            }
            brush = qw_xps_lookup_brush(brushes, brush_count, key);
            if (brush == NULL) {
                (void)snprintf(detail, sizeof(detail), "StaticResource brush is missing: %s", key);
                *status = qw_xps_issue(imp, "xps.resource_missing", detail, imp->page_source);
                return 0;
            }
        }
    }
    if (strcmp(qw_xps_local_name(brush), "ImageBrush") == 0) {
        fill->kind = QW_XPS_FILL_IMAGE;
        fill->brush = brush;
        fill->rgba[3] = 1.0;
        if (!qw_xps_brush_opacity(brush, fill->rgba)) {
            *status = qw_xps_issue(imp, "xps.brush_unsupported",
                                   "ImageBrush opacity is not a finite number", imp->page_source);
            return 0;
        }
        return 1;
    }
    if (strcmp(qw_xps_local_name(brush), "SolidColorBrush") == 0) {
        const char *color = qw_xml_attr_any(brush, "Color");
        fill->rgba[3] = 1.0;
        if (color != NULL && !qw_xps_parse_color(color, fill->rgba)) {
            *status = qw_xps_issue(imp, "xps.brush_unsupported",
                                   "SolidColorBrush Color is not supported", imp->page_source);
            return 0;
        }
        if (!qw_xps_brush_opacity(brush, fill->rgba)) {
            *status = qw_xps_issue(imp, "xps.brush_unsupported",
                                   "SolidColorBrush opacity is not a finite number", imp->page_source);
            return 0;
        }
        fill->kind = QW_XPS_FILL_SOLID;
        return 1;
    }
    (void)snprintf(detail, sizeof(detail), "unsupported brush element: %s",
                   qw_xps_local_name(brush));
    *status = qw_xps_issue(imp, "xps.brush_unsupported", detail, imp->page_source);
    return 0;
}

static QwirStatus qw_xps_add_image_draw(QwXpsImport *imp,
                                        const QwXpsTransform *state,
                                        const double path_rect[4],
                                        const QwXpsFill *fill) {
    const QwXmlNode *brush = fill->brush;
    const char *image_source = qw_xml_attr_any(brush, "ImageSource");
    const char *viewport_text = qw_xml_attr_any(brush, "Viewport");
    const char *viewbox_text = qw_xml_attr_any(brush, "Viewbox");
    char source[512];
    char detail[700];
    double viewport[4] = {0.0, 0.0, 0.0, 0.0};
    double destination[4], path_page[4], visible[4];
    QwirObjectId image_object, draw;
    QwirStatus status;
    int found = 0;

    if (image_source == NULL || image_source[0] == '\0') {
        return qw_xps_issue(imp, "xps.brush_unsupported",
                            "ImageBrush has no ImageSource", imp->page_source);
    }
    if (!qw_xps_normalize_part(imp->page_source, image_source, source, sizeof(source))) {
        (void)snprintf(detail, sizeof(detail), "invalid ImageSource part reference: %s", image_source);
        return qw_xps_issue(imp, "xps.brush_unsupported", detail, imp->page_source);
    }
    if (viewport_text != NULL) {
        if (!qw_xps_parse_doubles(viewport_text, viewport, 4) ||
            viewport[2] <= 0.0 || viewport[3] <= 0.0) {
            return qw_xps_issue(imp, "xps.brush_unsupported",
                                "ImageBrush Viewport is not a positive x,y,w,h rectangle",
                                imp->page_source);
        }
    } else {
        viewport[0] = path_rect[0];
        viewport[1] = path_rect[1];
        viewport[2] = path_rect[2];
        viewport[3] = path_rect[3];
    }
    if (viewbox_text != NULL) {
        double viewbox[4];
        if (!qw_xps_parse_doubles(viewbox_text, viewbox, 4)) {
            return qw_xps_issue(imp, "xps.brush_unsupported",
                                "ImageBrush Viewbox is not numeric", imp->page_source);
        }
        if (viewbox[0] != 0.0 || viewbox[1] != 0.0 ||
            viewbox[2] != 1.0 || viewbox[3] != 1.0) {
            return qw_xps_issue(imp, "xps.brush_unsupported",
                                "cropped ImageBrush Viewbox is not supported",
                                imp->page_source);
        }
    }
    status = qw_xps_get_image(imp, source, &image_object, &found);
    if (status != QWIR_OK || !found) return status;

    memcpy(destination, viewport, sizeof(destination));
    qw_xps_rect_apply(state, destination);
    memcpy(path_page, path_rect, sizeof(path_page));
    qw_xps_rect_apply(state, path_page);
    if (!qw_xps_rect_intersect(destination, path_page, visible)) {
        return QWIR_OK; /* image brush does not cover its filled path */
    }
    if (state->has_clip) {
        double clip[4] = {state->clip_x, state->clip_y, state->clip_w, state->clip_h};
        if (!qw_xps_rect_intersect(visible, clip, visible)) return QWIR_OK;
    }
    status = qw_xps_add_object(imp, imp->ids->image_draw, "image-draw",
                               &imp->image_draw_serial, &draw);
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "page",
        qwir_value_object_ref(imp->ids->page, imp->page_object));
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "order",
        qwir_value_int(imp->next_order));
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "image",
        qwir_value_object_ref(imp->ids->image, image_object));
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "x",
        qwir_value_length(destination[0] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "y",
        qwir_value_length(destination[1] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "width",
        qwir_value_length(destination[2] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "height",
        qwir_value_length(destination[3] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, draw, "opacity",
        qwir_value_float(fill->rgba[3]));
    if (status == QWIR_OK) {
        double clip_pt[4];
        clip_pt[0] = visible[0] * QW_XPS_DIP_TO_PT;
        clip_pt[1] = visible[1] * QW_XPS_DIP_TO_PT;
        clip_pt[2] = visible[2] * QW_XPS_DIP_TO_PT;
        clip_pt[3] = visible[3] * QW_XPS_DIP_TO_PT;
        status = qw_xps_add_clip(imp, draw, clip_pt);
    }
    if (status != QWIR_OK) return status;
    ++imp->next_order;
    return QWIR_OK;
}

static QwirStatus qw_xps_process_path(QwXpsImport *imp, const QwXpsTransform *parent,
                                      const QwXpsBrushEntry *brushes, size_t brush_count,
                                      const QwXmlNode *path) {
    QwXpsTransform state;
    QwXpsFill fill;
    QwirStatus status = QWIR_OK;
    double rect[4], page_rect[4];
    QwirObjectId object;

    if (qw_xml_attr_any(path, "Stroke") != NULL ||
        qw_xps_find_child(path, "Path.Stroke") != NULL) {
        return qw_xps_issue(imp, "xps.path_stroke_unsupported",
                            "Path Stroke is outside the M5 subset; the path is not drawn",
                            imp->page_source);
    }
    if (!qw_xps_element_transform(imp, parent, path, "Path", &state, &status) ||
        status != QWIR_OK) return status;
    if (!qw_xps_path_rect(path, rect)) {
        return qw_xps_issue(imp, "xps.path_geometry_unsupported",
                            "PathGeometry is not a closed axis-aligned rectangle",
                            imp->page_source);
    }
    if (!qw_xps_resolve_fill(imp, path, brushes, brush_count, &fill, &status)) {
        return status;
    }
    if (fill.kind == QW_XPS_FILL_IMAGE) {
        return qw_xps_add_image_draw(imp, &state, rect, &fill);
    }
    memcpy(page_rect, rect, sizeof(page_rect));
    qw_xps_rect_apply(&state, page_rect);
    status = qw_xps_add_object(imp, imp->ids->rect_fill, "rect",
                               &imp->rect_serial, &object);
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "page",
        qwir_value_object_ref(imp->ids->page, imp->page_object));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "order",
        qwir_value_int(imp->next_order));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "x",
        qwir_value_length(page_rect[0] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "y",
        qwir_value_length(page_rect[1] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "width",
        qwir_value_length(page_rect[2] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "height",
        qwir_value_length(page_rect[3] * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_set_color(imp, object, fill.rgba);
    if (status == QWIR_OK && state.has_clip) {
        double clip[4] = {state.clip_x * QW_XPS_DIP_TO_PT,
                          state.clip_y * QW_XPS_DIP_TO_PT,
                          state.clip_w * QW_XPS_DIP_TO_PT,
                          state.clip_h * QW_XPS_DIP_TO_PT};
        status = qw_xps_add_clip(imp, object, clip);
    }
    if (status != QWIR_OK) return status;
    ++imp->next_order;
    return QWIR_OK;
}

static QwirStatus qw_xps_process_glyphs(QwXpsImport *imp,
                                        const QwXpsTransform *parent,
                                        const QwXpsBrushEntry *brushes,
                                        size_t brush_count,
                                        const QwXmlNode *glyphs) {
    QwXpsTransform state;
    QwirStatus status = QWIR_OK;
    const char *text = qw_xml_attr_any(glyphs, "UnicodeString");
    const char *font_uri = qw_xml_attr_any(glyphs, "FontUri");
    const char *fill_text = qw_xml_attr_any(glyphs, "Fill");
    double origin_x[1], origin_y[1], em[1];
    double rgba[4] = {0.0, 0.0, 0.0, 1.0};
    double page_x, page_y, page_size;
    QwirObjectId object, font_object = QWIR_OBJECT_ID_NONE;

    if (!qw_xps_element_transform(imp, parent, glyphs, "Glyphs", &state, &status) ||
        status != QWIR_OK) return status;
    if (state.sx != state.sy) {
        return qw_xps_issue(imp, "xps.transform_unsupported",
                            "Glyphs requires isotropic axis-aligned scaling",
                            imp->page_source);
    }
    if (text == NULL ||
        !qw_xps_parse_doubles(qw_xml_attr_any(glyphs, "OriginX"), origin_x, 1) ||
        !qw_xps_parse_doubles(qw_xml_attr_any(glyphs, "OriginY"), origin_y, 1) ||
        !qw_xps_parse_doubles(qw_xml_attr_any(glyphs, "FontRenderingEmSize"), em, 1) ||
        em[0] <= 0.0) {
        return qw_xps_issue(imp, "xps.glyphs_unsupported",
                            "Glyphs requires UnicodeString, finite origin and positive FontRenderingEmSize",
                            imp->page_source);
    }
    if (fill_text != NULL) {
        if (qw_xps_parse_color(fill_text, rgba)) {
            /* parsed directly */
        } else {
            char key[128];
            const QwXmlNode *brush;
            if (!qw_xps_brush_key(fill_text, key, sizeof(key)) ||
                (brush = qw_xps_lookup_brush(brushes, brush_count, key)) == NULL ||
                strcmp(qw_xps_local_name(brush), "SolidColorBrush") != 0) {
                return qw_xps_issue(imp, "xps.glyphs_unsupported",
                                    "Glyphs Fill is not a supported solid color",
                                    imp->page_source);
            }
            rgba[3] = 1.0;
            if (qw_xml_attr_any(brush, "Color") != NULL &&
                !qw_xps_parse_color(qw_xml_attr_any(brush, "Color"), rgba)) {
                return qw_xps_issue(imp, "xps.glyphs_unsupported",
                                    "Glyphs resource color is unsupported",
                                    imp->page_source);
            }
            if (!qw_xps_brush_opacity(brush, rgba)) {
                return qw_xps_issue(imp, "xps.glyphs_unsupported",
                                    "Glyphs resource opacity is invalid",
                                    imp->page_source);
            }
        }
    }
    page_x = (state.sx * origin_x[0] + state.tx) * QW_XPS_DIP_TO_PT;
    page_y = (state.sy * origin_y[0] + state.ty) * QW_XPS_DIP_TO_PT;
    page_size = state.sy * em[0] * QW_XPS_DIP_TO_PT;
    if (font_uri != NULL && font_uri[0] != '\0') {
        char font_path[512];
        size_t font_length = strlen(font_uri);
        if (font_length > 6u &&
            strcmp(font_uri + font_length - 6u, ".odttf") == 0) {
            status = qw_xps_issue(imp, "xps.font_unsupported",
                                  "obfuscated .odttf fonts are not supported yet",
                                  imp->page_source);
            if (status != QWIR_OK) return status;
        } else if (!qw_xps_normalize_part(imp->page_source, font_uri,
                                          font_path, sizeof(font_path))) {
            status = qw_xps_issue(imp, "xps.font_unsupported",
                                  "FontUri is not a valid package part reference",
                                  imp->page_source);
            if (status != QWIR_OK) return status;
        } else {
            int found = 0;
            status = qw_xps_get_font(imp, font_path, &font_object, &found);
            if (status != QWIR_OK) return status;
            if (!found) font_object = QWIR_OBJECT_ID_NONE;
        }
    }

    status = qw_xps_add_object(imp, imp->ids->glyph_draw, "glyph",
                               &imp->glyph_serial, &object);
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "page",
        qwir_value_object_ref(imp->ids->page, imp->page_object));
    if (status == QWIR_OK && font_object != QWIR_OBJECT_ID_NONE) {
        status = qw_xps_assign(imp, object, "font",
            qwir_value_object_ref(imp->ids->font, font_object));
    }
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "order",
        qwir_value_int(imp->next_order));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "x",
        qwir_value_length(page_x));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "y",
        qwir_value_length(page_y));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "font_size",
        qwir_value_length(page_size));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "text",
        qwir_value_string(text, strlen(text)));
    if (status == QWIR_OK) status = qw_xps_assign(imp, object, "font_uri",
        qwir_value_string(font_uri != NULL ? font_uri : "",
                          font_uri != NULL ? strlen(font_uri) : 0u));
    if (status == QWIR_OK) status = qw_xps_set_color(imp, object, rgba);
    if (status == QWIR_OK && state.has_clip) {
        double clip[4] = {state.clip_x * QW_XPS_DIP_TO_PT,
                          state.clip_y * QW_XPS_DIP_TO_PT,
                          state.clip_w * QW_XPS_DIP_TO_PT,
                          state.clip_h * QW_XPS_DIP_TO_PT};
        status = qw_xps_add_clip(imp, object, clip);
    }
    if (status != QWIR_OK) return status;
    ++imp->next_order;
    return QWIR_OK;
}

static QwirStatus qw_xps_process_children(QwXpsImport *imp,
                                          const QwXmlNode *container,
                                          const QwXpsTransform *state,
                                          const QwXpsBrushEntry *brushes,
                                          size_t brush_count,
                                          unsigned depth);

static QwirStatus qw_xps_process_canvas(QwXpsImport *imp,
                                        const QwXmlNode *canvas,
                                        const QwXpsTransform *parent,
                                        const QwXpsBrushEntry *brushes,
                                        size_t brush_count,
                                        unsigned depth) {
    QwXpsTransform state;
    QwirStatus status = QWIR_OK;
    const QwXmlNode *clip_prop;
    if (!qw_xps_element_transform(imp, parent, canvas, "Canvas", &state, &status) ||
        status != QWIR_OK) return status;
    if (parent->has_clip) {
        state.has_clip = 1;
        state.clip_x = parent->clip_x;
        state.clip_y = parent->clip_y;
        state.clip_w = parent->clip_w;
        state.clip_h = parent->clip_h;
    }
    clip_prop = qw_xps_find_child(canvas, "Canvas.Clip");
    if (clip_prop != NULL) {
        const QwXmlNode *geometry = qw_xps_child_element(clip_prop);
        double local_clip[4];
        if (geometry == NULL ||
            strcmp(qw_xps_local_name(geometry), "RectangleGeometry") != 0 ||
            !qw_xps_parse_doubles(qw_xml_attr_any(geometry, "Rect"), local_clip, 4) ||
            local_clip[2] <= 0.0 || local_clip[3] <= 0.0) {
            return qw_xps_issue(imp, "xps.clip_unsupported",
                                "Canvas.Clip is not a positive RectangleGeometry",
                                imp->page_source);
        }
        qw_xps_rect_apply(&state, local_clip);
        if (state.has_clip) {
            double clip[4] = {state.clip_x, state.clip_y, state.clip_w, state.clip_h};
            double hit[4];
            if (!qw_xps_rect_intersect(clip, local_clip, hit)) return QWIR_OK;
            memcpy(local_clip, hit, sizeof(local_clip));
        }
        state.has_clip = 1;
        state.clip_x = local_clip[0];
        state.clip_y = local_clip[1];
        state.clip_w = local_clip[2];
        state.clip_h = local_clip[3];
    }
    return qw_xps_process_children(imp, canvas, &state, brushes, brush_count, depth + 1u);
}

static QwirStatus qw_xps_process_children(QwXpsImport *imp,
                                          const QwXmlNode *container,
                                          const QwXpsTransform *state,
                                          const QwXpsBrushEntry *brushes,
                                          size_t brush_count,
                                          unsigned depth) {
    size_t i;
    if (depth > 64u) {
        return qw_xps_issue(imp, "xps.depth_limit",
                            "visual tree nesting exceeds 64 levels", imp->page_source);
    }
    for (i = 0; i < container->child_count; ++i) {
        const QwXmlNode *child = container->children[i];
        const char *name;
        QwirStatus status;
        if (child->kind != QW_XML_ELEMENT) continue;
        name = qw_xps_local_name(child);
        if (strchr(name, '.') != NULL) continue;
        if (strcmp(name, "Path") == 0) {
            status = qw_xps_process_path(imp, state, brushes, brush_count, child);
        } else if (strcmp(name, "Glyphs") == 0) {
            status = qw_xps_process_glyphs(imp, state, brushes, brush_count, child);
        } else if (strcmp(name, "Canvas") == 0) {
            status = qw_xps_process_canvas(imp, child, state, brushes, brush_count, depth);
        } else {
            char detail[160];
            (void)snprintf(detail, sizeof(detail),
                           "unsupported visual element: %s", name);
            status = qw_xps_issue(imp, "xps.element_unsupported", detail,
                                  imp->page_source);
        }
        if (status != QWIR_OK) return status;
    }
    return QWIR_OK;
}

static void qw_xps_collect_brushes(const QwXmlNode *node,
                                   QwXpsBrushEntry *brushes, size_t *count,
                                   size_t capacity) {
    size_t i;
    if (node == NULL || node->kind != QW_XML_ELEMENT) return;
    {
        const char *name = qw_xps_local_name(node);
        if (strcmp(name, "ImageBrush") == 0 || strcmp(name, "SolidColorBrush") == 0) {
            const char *key = qw_xml_attr_any(node, "Key");
            if (key != NULL && *count < capacity) {
                brushes[*count].key = key;
                brushes[*count].node = node;
                ++*count;
            }
        }
    }
    for (i = 0; i < node->child_count; ++i) {
        if (node->children[i]->kind == QW_XML_ELEMENT) {
            qw_xps_collect_brushes(node->children[i], brushes, count, capacity);
        }
    }
}

static int qw_xps_read_part(QwXpsImport *imp, const char *path,
                            QwBuffer *out, QwError *error) {
    const QwZipEntry *entry = qw_zip_find(imp->zip, path);
    QwStatus status;
    if (entry == NULL) return 0;
    qw_buffer_init(out);
    qw_error_clear(error);
    status = qw_zip_read(imp->zip, entry, out, error);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(out);
        return -1;
    }
    return 1;
}

static QwirStatus qw_xps_page_placeholder(QwXpsImport *imp, uint32_t page_index,
                                          const char *path, double fallback_w,
                                          double fallback_h, const char *code,
                                          const char *detail) {
    QwirStatus status;
    char symbol[48];
    char info[640];
    QwirObjectId page;
    ++imp->page_serial;
    (void)snprintf(symbol, sizeof(symbol), "page-%u", imp->page_serial);
    status = qwir_txn_add_object(imp->txn, imp->ids->page, QWIR_XPS_HOST_MODULE,
                                 symbol, &page);
    if (status != QWIR_OK) return status;
    imp->page_object = page;
    (void)snprintf(imp->page_source, sizeof(imp->page_source), "%s", path);
    status = qw_xps_assign(imp, page, "width",
                           qwir_value_length(fallback_w * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "height",
                           qwir_value_length(fallback_h * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "order",
                           qwir_value_int((int64_t)page_index));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "source",
                           qwir_value_string(path, strlen(path)));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "present",
                           qwir_value_bool(false));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "xml",
                           qwir_value_bytes(NULL, 0u));
    if (status != QWIR_OK) return status;
    imp->next_order = 0;
    (void)snprintf(info, sizeof(info), "%s: %s", detail, path);
    return qw_xps_issue(imp, code, info, path);
}

static QwirStatus qw_xps_parse_page(QwXpsImport *imp, uint32_t page_index,
                                    const char *path, double fallback_w,
                                    double fallback_h) {
    QwBuffer raw;
    QwError error;
    QwArena *arena = NULL;
    QwXmlDoc *xml = NULL;
    const QwXmlNode *root;
    double width = fallback_w, height = fallback_h;
    QwirStatus status = QWIR_OK;
    int read_status = qw_xps_read_part(imp, path, &raw, &error);
    QwirObjectId page;
    char symbol[48];

    if (read_status <= 0) {
        return qw_xps_page_placeholder(imp, page_index, path, fallback_w, fallback_h,
                                       read_status == 0 ? "xps.page_missing"
                                                        : "xps.page_unreadable",
                                       read_status == 0 ? "PageContent part is missing"
                                                        : "PageContent part cannot be read");
    }
    arena = qw_arena_create(65536u);
    if (arena == NULL) {
        qw_buffer_free(&raw);
        return QWIR_E_NOMEM;
    }
    qw_error_clear(&error);
    xml = qw_xml_parse(arena, raw.data, raw.size, NULL, &error);
    root = xml != NULL ? qw_xml_root(xml) : NULL;
    if (root == NULL || strcmp(qw_xps_local_name(root), "FixedPage") != 0) {
        qw_arena_destroy(arena);
        status = qw_xps_page_placeholder(imp, page_index, path, fallback_w, fallback_h,
                                         "xps.page_unreadable",
                                         "FixedPage XML is malformed or has the wrong root");
        qw_buffer_free(&raw);
        return status;
    }
    {
        int has_w = 0, has_h = 0;
        double w = qw_xps_attr_double(root, "Width", fallback_w, &has_w);
        double h = qw_xps_attr_double(root, "Height", fallback_h, &has_h);
        if (has_w && w > 0.0) width = w;
        if (has_h && h > 0.0) height = h;
    }
    ++imp->page_serial;
    (void)snprintf(symbol, sizeof(symbol), "page-%u", imp->page_serial);
    status = qwir_txn_add_object(imp->txn, imp->ids->page, QWIR_XPS_HOST_MODULE,
                                 symbol, &page);
    if (status != QWIR_OK) goto done;
    imp->page_object = page;
    (void)snprintf(imp->page_source, sizeof(imp->page_source), "%s", path);
    status = qw_xps_assign(imp, page, "width",
                           qwir_value_length(width * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "height",
                           qwir_value_length(height * QW_XPS_DIP_TO_PT));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "order",
                           qwir_value_int((int64_t)page_index));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "source",
                           qwir_value_string(path, strlen(path)));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "present",
                           qwir_value_bool(true));
    if (status == QWIR_OK) status = qw_xps_assign(imp, page, "xml",
                           qwir_value_bytes(raw.data, raw.size));
    if (status != QWIR_OK) goto done;
    {
        QwXpsBrushEntry brushes[QW_XPS_MAX_BRUSHES];
        size_t brush_count = 0u;
        const QwXmlNode *resources = qw_xps_find_child(root, "FixedPage.Resources");
        QwXpsTransform identity = qw_xps_identity();
        if (resources != NULL) {
            size_t i;
            for (i = 0; i < resources->child_count; ++i) {
                if (resources->children[i]->kind == QW_XML_ELEMENT) {
                    qw_xps_collect_brushes(resources->children[i], brushes,
                                           &brush_count,
                                           sizeof(brushes) / sizeof(brushes[0]));
                }
            }
        }
        imp->next_order = 0;
        status = qw_xps_process_children(imp, root, &identity, brushes,
                                         brush_count, 0u);
    }
done:
    qw_xml_close(xml);
    qw_arena_destroy(arena);
    qw_buffer_free(&raw);
    return status;
}

typedef struct QwXpsNamedPass {
    QwXpsImport *imp;
    const char *base_part;
    uint32_t *page_count;
    unsigned *document_count;
} QwXpsNamedPass;

static QwirStatus qw_xps_page_content_handler(QwXpsNamedPass *pass,
                                              const QwXmlNode *node) {
    const char *source = qw_xml_attr_any(node, "Source");
    char path[512];
    double width = 816.0, height = 1056.0;
    int present;
    if (source == NULL ||
        !qw_xps_normalize_part(pass->base_part, source, path, sizeof(path))) {
        return QWIR_E_SYNTAX;
    }
    width = qw_xps_attr_double(node, "Width", width, &present);
    height = qw_xps_attr_double(node, "Height", height, &present);
    if (!(width > 0.0 && isfinite(width))) width = 816.0;
    if (!(height > 0.0 && isfinite(height))) height = 1056.0;
    return qw_xps_parse_page(pass->imp, (*pass->page_count)++, path, width, height);
}

static QwirStatus qw_xps_iterate_pages(QwXpsNamedPass *pass, const QwXmlNode *node) {
    size_t i;
    QwirStatus status;
    if (node == NULL || node->kind != QW_XML_ELEMENT) return QWIR_OK;
    if (strcmp(qw_xps_local_name(node), "PageContent") == 0) {
        return qw_xps_page_content_handler(pass, node);
    }
    for (i = 0; i < node->child_count; ++i) {
        if (node->children[i]->kind != QW_XML_ELEMENT) continue;
        status = qw_xps_iterate_pages(pass, node->children[i]);
        if (status != QWIR_OK) return status;
    }
    return QWIR_OK;
}

static QwirStatus qw_xps_parse_package(QwXpsImport *imp, const uint8_t *data,
                                       size_t size) {
    QwBuffer buffer;
    QwError error;
    QwArena *arena = NULL;
    QwXmlDoc *xml = NULL;
    const QwXmlNode *root;
    char sequence_path[512] = "";
    QwirStatus status = QWIR_E_CORRUPT;
    unsigned document_count = 0u;
    uint32_t page_count = 0u;

    qw_buffer_init(&buffer);
    imp->zip_arena = qw_arena_create(262144u);
    if (imp->zip_arena == NULL) return QWIR_E_NOMEM;
    qw_error_clear(&error);
    imp->zip = qw_zip_open(imp->zip_arena, data, size, NULL, &error);
    if (imp->zip == NULL) return QWIR_E_CORRUPT;

    arena = qw_arena_create(32768u);
    if (arena == NULL) return QWIR_E_NOMEM;
    if (qw_xps_read_part(imp, "_rels/.rels", &buffer, &error) != 1) {
        status = QWIR_E_NOT_FOUND;
        goto cleanup;
    }
    xml = qw_xml_parse(arena, buffer.data, buffer.size, NULL, &error);
    if (xml == NULL || qw_xml_root(xml) == NULL) {
        status = QWIR_E_CORRUPT;
        goto cleanup;
    }
    {
        size_t stack_capacity = 128u, stack_count = 0u;
        const QwXmlNode *stack[128];
        stack[stack_count++] = qw_xml_root(xml);
        while (stack_count > 0u && sequence_path[0] == '\0') {
            const QwXmlNode *node = stack[--stack_count];
            size_t i;
            if (node->kind == QW_XML_ELEMENT &&
                strcmp(qw_xps_local_name(node), "Relationship") == 0) {
                const char *type = qw_xml_attr_any(node, "Type");
                const char *target = qw_xml_attr_any(node, "Target");
                if (type != NULL && target != NULL &&
                    strstr(type, "fixedrepresentation") != NULL &&
                    qw_xps_normalize_part(NULL, target, sequence_path,
                                          sizeof(sequence_path))) {
                    break;
                }
            }
            for (i = node->child_count; i > 0u; --i) {
                const QwXmlNode *child = node->children[i - 1u];
                if (child->kind == QW_XML_ELEMENT && stack_count < stack_capacity) {
                    stack[stack_count++] = child;
                }
            }
        }
    }
    if (sequence_path[0] == '\0') {
        status = QWIR_E_CORRUPT;
        goto cleanup;
    }
    qw_xml_close(xml);
    xml = NULL;
    qw_buffer_free(&buffer);
    qw_buffer_init(&buffer);
    qw_arena_destroy(arena);
    arena = qw_arena_create(32768u);
    if (arena == NULL) return QWIR_E_NOMEM;

    if (qw_xps_read_part(imp, sequence_path, &buffer, &error) != 1) {
        status = QWIR_E_CORRUPT;
        goto cleanup;
    }
    xml = qw_xml_parse(arena, buffer.data, buffer.size, NULL, &error);
    root = xml != NULL ? qw_xml_root(xml) : NULL;
    if (root == NULL || strcmp(qw_xps_local_name(root), "FixedDocumentSequence") != 0) {
        status = QWIR_E_CORRUPT;
        goto cleanup;
    }
    {
        size_t stack_capacity = 128u, stack_count = 0u;
        const QwXmlNode *stack[128];
        size_t i;
        for (i = root->child_count; i > 0u; --i) {
            const QwXmlNode *child = root->children[i - 1u];
            if (child->kind == QW_XML_ELEMENT && stack_count < stack_capacity) {
                stack[stack_count++] = child;
            }
        }
        while (stack_count > 0u) {
            const QwXmlNode *node = stack[--stack_count];
            if (strcmp(qw_xps_local_name(node), "DocumentReference") == 0) {
                const char *source = qw_xml_attr_any(node, "Source");
                char document_path[512];
                QwBuffer doc_buffer;
                QwXmlDoc *doc_xml = NULL;
                const QwXmlNode *doc_root;
                QwXpsNamedPass pass;
                if (source == NULL ||
                    !qw_xps_normalize_part(sequence_path, source, document_path,
                                           sizeof(document_path))) {
                    status = QWIR_E_CORRUPT;
                    goto cleanup;
                }
                if (qw_xps_read_part(imp, document_path, &doc_buffer, &error) != 1) {
                    status = QWIR_E_CORRUPT;
                    goto cleanup;
                }
                doc_xml = qw_xml_parse(arena, doc_buffer.data, doc_buffer.size,
                                       NULL, &error);
                qw_buffer_free(&doc_buffer);
                doc_root = doc_xml != NULL ? qw_xml_root(doc_xml) : NULL;
                if (doc_root == NULL ||
                    strcmp(qw_xps_local_name(doc_root), "FixedDocument") != 0) {
                    status = QWIR_E_CORRUPT;
                    goto cleanup;
                }
                pass.imp = imp;
                pass.base_part = document_path;
                pass.page_count = &page_count;
                pass.document_count = &document_count;
                status = qw_xps_iterate_pages(&pass, doc_root);
                /* The page-fit transaction owns the values; XML can go now. */
                if (doc_xml != NULL) qw_xml_close(doc_xml);
                if (status != QWIR_OK) goto cleanup;
                ++document_count;
                continue;
            }
            for (i = node->child_count; i > 0u; --i) {
                const QwXmlNode *child = node->children[i - 1u];
                if (child->kind == QW_XML_ELEMENT && stack_count < stack_capacity) {
                    stack[stack_count++] = child;
                }
            }
        }
    }
    if (document_count == 0u || page_count == 0u) status = QWIR_E_CORRUPT;
    else status = QWIR_OK;

cleanup:
    if (xml != NULL) qw_xml_close(xml);
    if (arena != NULL) qw_arena_destroy(arena);
    qw_buffer_free(&buffer);
    return status;
}

QwirStatus qwir_xps_import_qwir(QwirContext *context,
                                 const QwirXpsDialectIds *ids,
                                 const uint8_t *data, size_t size,
                                 QwirSnapshot **out_snapshot, QwReport *report) {
    QwXpsImport imp;
    QwirSnapshot *root = NULL;
    QwirStatus status;
    size_t i;
    if (out_snapshot == NULL) return QWIR_E_INVALID_ARGUMENT;
    *out_snapshot = NULL;
    if (context == NULL || ids == NULL || data == NULL || size == 0u ||
        ids->page == QWIR_TYPE_ID_NONE || ids->image == QWIR_TYPE_ID_NONE ||
        ids->font == QWIR_TYPE_ID_NONE ||
        ids->rect_fill == QWIR_TYPE_ID_NONE || ids->image_draw == QWIR_TYPE_ID_NONE ||
        ids->glyph_draw == QWIR_TYPE_ID_NONE || ids->issue == QWIR_TYPE_ID_NONE) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    memset(&imp, 0, sizeof(imp));
    imp.context = context;
    imp.ids = ids;
    imp.report = report;
    status = qwir_snapshot_create(context, &root);
    if (status != QWIR_OK) return status;
    status = qwir_txn_begin(context, root, &imp.txn);
    if (status != QWIR_OK) {
        qwir_snapshot_release(root);
        return status;
    }
    status = qw_xps_parse_package(&imp, data, size);
    if (status == QWIR_OK) {
        QwirSnapshot *published = NULL;
        status = qwir_txn_commit(imp.txn, &published);
        imp.txn = NULL; /* commit consumes the transaction on every outcome */
        if (status == QWIR_OK) {
            *out_snapshot = published;
        }
    } else if (imp.txn != NULL) {
        qwir_txn_release(imp.txn);
        imp.txn = NULL;
    }
    for (i = 0; i < imp.image_count; ++i) free(imp.images[i].source);
    free(imp.images);
    for (i = 0; i < imp.font_count; ++i) free(imp.fonts[i].source);
    free(imp.fonts);
    if (imp.zip != NULL) qw_zip_close(imp.zip);
    if (imp.zip_arena != NULL) qw_arena_destroy(imp.zip_arena);
    qwir_snapshot_release(root);
    return status;
}
