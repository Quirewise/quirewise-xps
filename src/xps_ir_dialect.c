/* Optional M5 XPS QWIR dialect registration. */
#include "quirewise/xps/xps_ir.h"

#include <stddef.h>
#include <string.h>

#define QW_XPS_ARRAY_LEN(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

static const QwirPropertyDecl qw_xps_page_props[] = {
    {"width", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"height", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"order", (QwirTypeId)QWIR_TYPE_INT, QWIR_PROPERTY_REQUIRED},
    {"source", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"present", (QwirTypeId)QWIR_TYPE_BOOL, QWIR_PROPERTY_REQUIRED},
    {"xml", (QwirTypeId)QWIR_TYPE_BYTES, QWIR_PROPERTY_REQUIRED},
    {"core_properties_xml", (QwirTypeId)QWIR_TYPE_BYTES, 0u},
};

static const QwirPropertyDecl qw_xps_image_props[] = {
    {"media_type", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"data", (QwirTypeId)QWIR_TYPE_BYTES, QWIR_PROPERTY_REQUIRED},
    {"source", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
};

static const QwirPropertyDecl qw_xps_font_props[] = {
    {"media_type", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"data", (QwirTypeId)QWIR_TYPE_BYTES, QWIR_PROPERTY_REQUIRED},
    {"source", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
};

/* page is filled with the registered Page type before definition. */
static const QwirPropertyDecl qw_xps_rect_fill_props[] = {
    {"page", QWIR_TYPE_ID_NONE, QWIR_PROPERTY_REQUIRED},
    {"order", (QwirTypeId)QWIR_TYPE_INT, QWIR_PROPERTY_REQUIRED},
    {"x", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"y", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"width", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"height", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"r", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"g", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"b", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"alpha", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"clip_x", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_y", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_width", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_height", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
};

static const QwirPropertyDecl qw_xps_image_draw_props[] = {
    {"page", QWIR_TYPE_ID_NONE, QWIR_PROPERTY_REQUIRED},
    {"order", (QwirTypeId)QWIR_TYPE_INT, QWIR_PROPERTY_REQUIRED},
    {"image", QWIR_TYPE_ID_NONE, QWIR_PROPERTY_REQUIRED},
    {"x", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"y", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"width", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"height", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"opacity", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"clip_x", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_y", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_width", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_height", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
};

static const QwirPropertyDecl qw_xps_glyph_draw_props[] = {
    {"page", QWIR_TYPE_ID_NONE, QWIR_PROPERTY_REQUIRED},
    {"font", QWIR_TYPE_ID_NONE, 0u},
    {"order", (QwirTypeId)QWIR_TYPE_INT, QWIR_PROPERTY_REQUIRED},
    {"x", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"y", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"font_size", (QwirTypeId)QWIR_TYPE_LENGTH, QWIR_PROPERTY_REQUIRED},
    {"text", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"font_uri", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"r", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"g", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"b", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"alpha", (QwirTypeId)QWIR_TYPE_FLOAT, QWIR_PROPERTY_REQUIRED},
    {"clip_x", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_y", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_width", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
    {"clip_height", (QwirTypeId)QWIR_TYPE_LENGTH, 0u},
};

static const QwirPropertyDecl qw_xps_issue_props[] = {
    {"page", QWIR_TYPE_ID_NONE, QWIR_PROPERTY_REQUIRED},
    {"order", (QwirTypeId)QWIR_TYPE_INT, QWIR_PROPERTY_REQUIRED},
    {"code", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"detail", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"part", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
    {"severity", (QwirTypeId)QWIR_TYPE_STRING, QWIR_PROPERTY_REQUIRED},
};

static QwirStatus qw_xps_define(QwirContext *context, QwirTypeKind kind,
                                const char *name, const QwirPropertyDecl *props,
                                uint32_t count, QwirTypeId *out) {
    QwirTypeDecl decl;
    memset(&decl, 0, sizeof(decl));
    decl.struct_size = (uint32_t)sizeof(decl);
    decl.abi_version = QWIR_ABI_VERSION;
    decl.namespace_name = QWIR_XPS_DIALECT_NAMESPACE;
    decl.name = name;
    decl.version = QWIR_XPS_DIALECT_VERSION;
    decl.kind = kind;
    decl.properties = props;
    decl.property_count = count;
    return qwir_context_define_type(context, &decl, out);
}

QwirStatus qwir_xps_register_dialect(QwirContext *context,
                                     QwirXpsDialectIds *out_ids) {
    QwirXpsDialectIds ids = QWIR_XPS_DIALECT_IDS_INIT;
    QwirPropertyDecl props[16];
    QwirStatus status;

    if (out_ids == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }
    memset(out_ids, 0, sizeof(*out_ids));
    if (context == NULL) {
        return QWIR_E_INVALID_ARGUMENT;
    }

    status = qw_xps_define(context, QWIR_TYPE_KIND_OBJECT, "Page",
                           qw_xps_page_props, QW_XPS_ARRAY_LEN(qw_xps_page_props),
                           &ids.page);
    if (status != QWIR_OK) {
        goto failed;
    }
    status = qw_xps_define(context, QWIR_TYPE_KIND_RESOURCE, "Image",
                           qw_xps_image_props, QW_XPS_ARRAY_LEN(qw_xps_image_props),
                           &ids.image);
    if (status != QWIR_OK) {
        goto failed;
    }
    status = qw_xps_define(context, QWIR_TYPE_KIND_RESOURCE, "Font",
                           qw_xps_font_props, QW_XPS_ARRAY_LEN(qw_xps_font_props),
                           &ids.font);
    if (status != QWIR_OK) {
        goto failed;
    }

    memcpy(props, qw_xps_rect_fill_props, sizeof(qw_xps_rect_fill_props));
    props[0].type = ids.page;
    status = qw_xps_define(context, QWIR_TYPE_KIND_OBJECT, "RectFill", props,
                           QW_XPS_ARRAY_LEN(qw_xps_rect_fill_props), &ids.rect_fill);
    if (status != QWIR_OK) {
        goto failed;
    }

    memcpy(props, qw_xps_image_draw_props, sizeof(qw_xps_image_draw_props));
    props[0].type = ids.page;
    props[2].type = ids.image;
    status = qw_xps_define(context, QWIR_TYPE_KIND_OBJECT, "ImageDraw", props,
                           QW_XPS_ARRAY_LEN(qw_xps_image_draw_props),
                           &ids.image_draw);
    if (status != QWIR_OK) {
        goto failed;
    }

    memcpy(props, qw_xps_glyph_draw_props, sizeof(qw_xps_glyph_draw_props));
    props[0].type = ids.page;
    props[1].type = ids.font;
    status = qw_xps_define(context, QWIR_TYPE_KIND_OBJECT, "GlyphDraw", props,
                           QW_XPS_ARRAY_LEN(qw_xps_glyph_draw_props),
                           &ids.glyph_draw);
    if (status != QWIR_OK) {
        goto failed;
    }

    memcpy(props, qw_xps_issue_props, sizeof(qw_xps_issue_props));
    props[0].type = ids.page;
    status = qw_xps_define(context, QWIR_TYPE_KIND_OBJECT, "Issue", props,
                           QW_XPS_ARRAY_LEN(qw_xps_issue_props), &ids.issue);
    if (status != QWIR_OK) {
        goto failed;
    }
    *out_ids = ids;
    return QWIR_OK;

failed:
    memset(out_ids, 0, sizeof(*out_ids));
    return status;
}
