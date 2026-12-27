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
