#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "xps_ir_util.h"

const char *qw_xps_trim(const char *text) {
    if (text == NULL) {
        return "";
    }
    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        ++text;
    }
    return text;
}

int qw_xps_parse_doubles(const char *text, double *out, int count) {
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

double qw_xps_attr_double(const QwXmlNode *node, const char *name,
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

int qw_xps_parse_color(const char *text, double rgba[4]) {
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

static int qw_xps_bound_names(const QwXmlNode *node) {
    size_t i;
    if (node->kind != QW_XML_ELEMENT) return 1;
    if (strchr(node->qname, ':') && (!node->uri || !*node->uri)) return 0;
    for (i = 0; i < node->attribute_count; ++i) {
        const QwXmlAttr *a = &node->attributes[i];
        if (strchr(a->qname, ':') && strncmp(a->qname, "xmlns:", 6u) &&
            strncmp(a->qname, "xml:", 4u) && (!a->uri || !*a->uri)) return 0;
    }
    for (i = 0; i < node->child_count; ++i)
        if (!qw_xps_bound_names(node->children[i])) return 0;
    return 1;
}

/* The general DOM reader accepts literal ampersands. Check references in
 * the original markup before copying the part unchanged into a new OPC. */
static int qw_xps_xml_references(const char *p) {
    while (*p) {
        const char *end = NULL;
        if (!strncmp(p, "<!--", 4u)) end = "-->";
        else if (!strncmp(p, "<![CDATA[", 9u)) end = "]]>";
        else if (!strncmp(p, "<?", 2u)) end = "?>";
        if (end) {
            p = strstr(p + 2, end);
            if (!p) return 0;
            p += strlen(end);
            continue;
        }
        if (*p++ != '&') continue;
        if (!strncmp(p, "amp;", 4u)) p += 4;
        else if (!strncmp(p, "lt;", 3u) || !strncmp(p, "gt;", 3u)) p += 3;
        else if (!strncmp(p, "quot;", 5u) || !strncmp(p, "apos;", 5u)) p += 5;
        else if (*p == '#') {
            unsigned n = 0, radix = 10;
            const char *first;
            ++p;
            if (*p == 'x') { ++p; radix = 16; }
            first = p;
            while (*p && *p != ';') {
                int digit = qw_xps_hex_digit(*p++);
                if (digit < 0 || (unsigned)digit >= radix) return 0;
                n = n * radix + (unsigned)digit;
                if (n > 0x10ffffu) return 0;
            }
            if (p == first || *p++ != ';' ||
                (n < 32u && n != 9u && n != 10u && n != 13u) ||
                (n >= 0xd800u && n <= 0xdfffu) || n == 0xfffeu || n == 0xffffu)
                return 0;
        } else return 0;
    }
    return 1;
}

static QwirStatus qw_xps_core_references(const uint8_t *data, size_t size) {
    size_t i, n = 0;
    int valid;
    int wide = size >= 2u && ((data[0] == 0xff && data[1] == 0xfe) ||
                              (data[0] == 0xfe && data[1] == 0xff));
    char *text;
    if (size == SIZE_MAX || (wide && (size & 1u))) return QWIR_E_CORRUPT;
    text = malloc(size + 1u);
    if (!text) return QWIR_E_NOMEM;
    for (i = wide ? 2u : 0u; i < size; i += wide ? 2u : 1u) {
        unsigned ch = data[i];
        if (wide) ch = data[0] == 0xff ? ch + 256u * data[i+1] : 256u * ch + data[i+1];
        if (!ch) { free(text); return QWIR_E_CORRUPT; }
        text[n++] = ch < 128u ? (char)ch : '?';
    }
    text[n] = 0;
    valid = qw_xps_xml_references(text);
    free(text);
    return valid ? QWIR_OK : QWIR_E_CORRUPT;
}

int qw_xps_unique_core_id(const QwXmlNode *root, const QwXmlNode *rel) {
    size_t i;
    const char *id = qw_xml_attr_any(rel, "Id");
    if (!id || !*id) return 0;
    for (i = 0; i < root->child_count; ++i) {
        const QwXmlNode *child = root->children[i];
        const char *other;
        if (child == rel || child->kind != QW_XML_ELEMENT) continue;
        other = qw_xml_attr_any(child, "Id");
        if (other && !strcmp(id, other)) return 0;
    }
    return 1;
}

QwirStatus qw_xps_check_core_xml(const uint8_t *data, size_t size) {
    QwError error;
    QwArena *arena;
    QwXmlDoc *doc;
    const QwXmlNode *root;
    int valid;
    if (!data || !size) return QWIR_E_CORRUPT;
    arena = qw_arena_create(4096u);
    if (!arena) return QWIR_E_NOMEM;
    qw_error_clear(&error);
    doc = qw_xml_parse(arena, data, size, NULL, &error);
    root = doc ? qw_xml_root(doc) : NULL;
    valid = root && qw_xps_bound_names(root) && root->local && !strcmp(root->local, "coreProperties") &&
            root->uri && !strcmp(root->uri,
                "http://schemas.openxmlformats.org/package/2006/metadata/core-properties");
    if (doc) qw_xml_close(doc);
    qw_arena_destroy(arena);
    return valid ? qw_xps_core_references(data, size) : QWIR_E_CORRUPT;
}
